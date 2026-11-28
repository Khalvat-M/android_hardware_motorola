# Motorola AIDL face HAL

`android.hardware.biometrics.face-service.motorola` is an AIDL V4
`android.hardware.biometrics.face.IFace` implementation for Motorola devices.

It is an AIDL front-end for the vendor's own face engine. On every Motorola
device that supports face unlock, that engine is a HIDL 1.0
`android.hardware.biometrics.face@1.0` service which owns the trusted-app
templates, the authenticator id and the lockout counter. The AIDL service
forwards the session lifecycle to it, so the enrollment data the vendor stored
before an upgrade keeps working and no algorithm has to be reimplemented.

## Why this is needed

LineageOS 24.0 only registers a face sensor when one of these is true:

* `config_biometric_sensors` contains a face modality (this selects the legacy
  HIDL path), or
* an AIDL `android.hardware.biometrics.face.IFace` instance is declared in the
  VINTF manifest.

The Motorola device overlays in this tree only declare the fingerprint sensor:

```xml
<string-array name="config_biometric_sensors" translatable="false">
    <item>0:2:15</item> <!-- ID0:Fingerprint:Strong -->
</string-array>
```

So on LineageOS these devices currently have no face sensor at all, even though
the vendor face HAL runs and works. Installing this package declares the AIDL
instance and the framework then talks to it, while the vendor HIDL service keeps
running underneath and still owns the templates.

### Why not the legacy HIDL bridge instead

The framework still carries the pre-AIDL path: a face entry in
`config_biometric_sensors` makes `AuthService` load
`HidlToAidlSensorAdapter`, which wraps `android.hardware.biometrics.face@1.0`
in the same AIDL interface, uses the same `/data/vendor_de/<user>/facedata`
store and the same enrollment limits. Registering the vendor engine that way
needed no new code at all: `android.hardware.biometrics.face@1.0` in
`PRODUCT_PACKAGES` plus `<item>1:1:4095</item>` (ID1:Face:Convenience) in each
device's `config_biometric_sensors` overlay.

It was rejected for these reasons:

* The bridge resolves the engine as `IBiometricsFace::getService()` with no
  instance name, so it only ever finds instance `default`. The Motorola shim's
  init script passes no argument and its binary contains no instance string, so
  whether it registers as `default` cannot be established without booting a
  device. This HAL tries `default` and then `faceauth` instead.
* It depends on the deprecated V1.0 bridge, which is scheduled to be removed
  from the framework, so the overlay would have to be undone again.
* The overlay advertises a face sensor unconditionally. On `xpeng`, `hiphi` and
  `rtwo`, which ship no engine, the framework would offer face unlock that can
  never work. This service registers only when the engine answers.
* One AIDL package covers every HIDL-engine device, instead of a per-device
  overlay edit plus a HIDL manifest entry.

None of this makes the bridge wrong; it is simply the shorter-lived option.

## Device families

The blobs split into two groups. The split is *not* about ArcSoft: ArcSoft is
the name of the stock enrollment app (`MotoFaceUnlockArcSoft`), not the engine.

### HIDL 1.0 face engine family

| Device | Codename | Vendor face service | Engine libraries |
| --- | --- | --- | --- |
| moto edge 20 | berlin | `face@1.0-service.faceauth` | same Face3D libraries, from `sm7325-common` |
| moto edge (2021) | berlna | `face@1.0-service.faceauth` | same Face3D libraries, from `sm7325-common` |
| moto edge 30 fusion / g stylus 5G | dubai | `face@1.0-service.faceauth` | `libFace3D_hlos.so`, `libFace3DTA.so`, `libface3d_dev.so`, from `sm7325-common` |
| moto edge 40 pro | rtwo | none shipped in the RETUS/RETCN dumps | same Face3D libraries, from `sm8550-common` |
| moto edge 50 ultra | hiphi | none in the 14 U1SHS34.1 RETAIL dump | same Face3D libraries and the `face3d` model, own copy |
| moto edge 50 pro | tundra | `face@1.0-service.faceauth` | same Face3D libraries, from `sm7325-common` |
| moto g82 | xpeng | none in either Android 12 dump | same Face3D libraries, from `sm7325-common` |

`libFace3D_hlos.so` is Qualcomm's Face3D engine
(`vendor/qcom/proprietary/biometrics/face3d-noship/.../FaceAuthManager_impl.cpp`
is in its strings). It loads encrypted QCNN models from `/vendor/etc/face3d` and
talks to `libFace3DTA.so` plus the QSEECom trusted app. The Motorola service is
a separate 47 KB HIDL shim that captures through the camera2 NDK and has no
Face3D dependency of its own; this HAL replaces only that shim.

`rtwo`'s blobs contain the Face3D libraries (shipped by `sm8550-common`) but no
face HAL service and no `/vendor/etc/face3d` models, and its
`MotoFaceUnlockArcSoft.apk` has no native libraries, so the RETUS/RETCN builds
in `/media/themard/SSHD/blobs` do not expose a face engine to anything. This HAL
therefore finds no HIDL service there and does not register a sensor.

### AIDL 4 engine (do not install this HAL)

| Device | Codename | Vendor face service | Engine libraries |
| --- | --- | --- | --- |
| moto edge 60 / canyon | CTWO | `face-service.face-isv` (AIDL 4) and a legacy `face@1.0-service.face` | `libFaceUnlock.so` (Tetras.AI / AISV), `TETRASAI` TA |
| moto edge 70 | vantage | `face-service.face-isv` (AIDL 4) | `libFaceUnlock.so`, `/vendor/etc/tetras` |

Vantage has no ArcSoft face blobs because its face engine is Tetras.AI; the
`libarcsoft_*` libraries on that device are camera post-processing only.

These devices already ship an AIDL `IFace` that registers
`android.hardware.biometrics.face.IFace/default`. Installing this package on
them would make two services claim the same instance, so it must not be added to
their product.

## Blob requirements

The AIDL HAL is a front-end only. It registers a face sensor when the vendor
HIDL engine answers `IBiometricsFace::getService("default")` or
`getService("faceauth")`, and exits without registering when neither does. The
engine and its init script were missing from every blob list, and the
secureprocessor service it talks to was missing too, so before these entries a
Lineage image built from this tree had the AIDL HAL but no engine underneath it.

### Engine script and service

The engine is a 47 KB HIDL shim started by a stock init script:

```
/vendor/bin/hw/android.hardware.biometrics.face@1.0-service.faceauth
/vendor/etc/init/android.hardware.biometrics.face@1.0-service.faceauth.rc
```

The script needs no change (`class hal`, `user system`, `group camera system`)
and the binary is labelled `vendor_biometricsface_exec` by this repository's
`file_contexts`, so no per-device sepolicy or product rule is needed. The engine
and its script go in the per-device list of every device whose dump has them
(`berlin`, `berlna`, `dubai` and `tundra`), because they are tied to that
device's AIDL package:

```make
# Face
vendor/bin/hw/android.hardware.biometrics.face@1.0-service.faceauth
vendor/etc/init/android.hardware.biometrics.face@1.0-service.faceauth.rc
```

Those entries are unpinned, so they come from each device's own dump (`berlin`
T1RGS33.135-109-9-29, `berlna` T1RMS33.1-110-17-12, `dubai`
U1RDS34.80-40-5-6, `tundra` U1SJS34.2-92-10-9). The binary and its script are
byte-identical on all four. The engine's `DT_NEEDED` lists
`android.hardware.biometrics.face@1.0.so` and the four
`vendor.qti.hardware.secureprocessor.*@1.0` client libraries. The face interface
library is not a blob: it is installed next to the AIDL HAL because the HAL
links it. The engine stays per device even though all four ship the same binary:
`xpeng` inherits the same common list but its dumps ship no engine for the TEE
app the engine would talk to, so a common entry would start a service that
device never had.

The secureprocessor init script and client libraries are common, so they live in
`sm7325-common/proprietary-files.txt` with the rest of the QTI plumbing, sourced
from the reference edge 30 dump the list header names. Its service binary is
*not* common: every device's dump ships a different build of
`vendor.qti.hardware.secureprocessor@1.0`, so each device lists its own copy
(`berlin`, `berlna`, `dubai`, `tundra` and `xpeng`).
`qva/vendor/common/file_contexts` already labels
`vendor.qti.hardware.secureprocessor@1.0` as
`vendor_hal_secureprocessor_qti_exec` on both SoC families, so that service only
needs to be listed.

The remaining `DT_NEEDED` libraries — `libQSEEComAPI.so`,
`libcamera2ndk_vendor.so`, `libhidlbase`, `libui`, `libion` and the rest — are
already shipped by the common device trees.

`ro.face.moto_unlock_service`, set by `MotoFaceUnlockArcSoft`'s own
`/product/etc/init` file, is not read by the engine and is not needed.

### Face3D libraries and models

The engine does not link the Face3D libraries and does not read
`/vendor/etc/face3d`; its `DT_NEEDED` list is HIDL base, the face 1.0 interface,
the secureprocessor clients and the camera2 NDK. `libFace3D_hlos.so` is what
reads `/vendor/etc/face3d/qcnn_concat_file_model-0324_2_encrypted` and
`..._QCNN_64_eye_liveness_i8_encrypted`, and it belongs to the stock camera/face
pipeline. Every sm7325 device ships the same three libraries, so `berlin`,
`berlna`, `dubai`, `tundra` and `xpeng` take them from `sm7325-common`; `rtwo`
ships the same files and takes them from `sm8550-common`; `hiphi` keeps its own
copy, which is a different build. Neither this HAL nor their camera HAL links
them. Missing models do not stop the engine from registering.

`MotoFaceUnlockArcSoft.apk` does carry ArcSoft's own JNI libraries
(`lib/arm64/libarcsoft_faceid.so`, `libarcsoft-lib.so`, `libmpbase.so`), but
they are the enrollment app's pipeline, not the framework biometric engine, and
LineageOS does not use that app.

### What the dumps actually contain

| Device | Engine + rc | `/vendor/etc/face3d` | secureprocessor |
| --- | --- | --- | --- |
| berlin | yes | no | yes |
| berlna | yes | no | yes |
| dubai | yes | no | yes |
| tundra | yes | no | yes |
| hiphi | no | `qcnn_concat_file_model-0324_2_encrypted` | no |
| rtwo | no | no | no |
| xpeng | no | no | yes |

`hiphi`, `rtwo` and `xpeng` have neither the engine binary nor its init script,
so none of those products installs this package: with no `IBiometricsFace` to
talk to, the service would exit immediately and its VINTF fragment would
advertise an instance that never appears. Face unlock on them needs a dump that
ships the engine (or a verified copy of the engine and its script from a
matching Motorola build) before the package can be added. `rtwo` additionally
has no `/vendor/etc/face3d` directory, so even a native Face3D backend would
have no models to load.

## Integration

Add the package to the product that has the HIDL face service:

```make
PRODUCT_PACKAGES += \
    android.hardware.biometrics.face-service.motorola
```

The VINTF fragment is installed by the package; the device no longer needs a
HIDL face entry in its manifest. The vendor service is still started by its own
`/vendor/etc/init` script, and the HAL finds it through `hwservicemanager`.

The sepolicy domain lives in `hardware/motorola/sepolicy/qti/vendor` and the
executable label is in that directory's `file_contexts`, so no per-device
sepolicy is needed.

The framework already runs face in AIDL mode on these devices because
`config_biometric_sensors` has no face entry, so no overlay change is required.

## Limitations

* `detectInteraction` is not supported by the vendor engine and is reported as
  such in `SensorProps`.
* The preview is rendered by the framework (`halControlsPreview = false`), as it
  is for the stock HIDL HAL.
* `invalidateAuthenticatorId` cannot rotate the id in the vendor trusted app
  (HIDL 1.0 has no such call; the framework's own HIDL face adapter reports it
  as unsupported). It returns the engine's current id so the value the framework
  caches keeps matching the id the engine puts into authentication tokens.
* A native backend (driving `libFace3D_hlos.so` or `libFaceUnlock.so` directly)
  is not implemented. It would be needed for devices that ship the engine but no
  service, such as the `rtwo` dumps above, and would require the proprietary
  Face3D command-ticket and SCVE image ABI. On `rtwo` it would still have no
  models to load: the dumps ship no `/vendor/etc/face3d`.

## Layout

```
Face.cpp, Face.h    IFace: sensor props and session creation
Session.cpp, .h     ISession: AIDL lifecycle, lockout and enrollment callbacks
HidlFace.cpp, .h    client for the vendor HIDL 1.0 face service
Mapping.h           HIDL/AIDL enum mapping and hw_auth_token serialization
service.cpp         service entry point
```

The AIDL plumbing follows the shape of the OnePlus face HAL
(`hardware/oneplus/aidl/face`) so the two can be compared.
