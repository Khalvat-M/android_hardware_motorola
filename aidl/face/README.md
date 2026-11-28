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

The blobs split into five groups: the HIDL 1.0 engine this AIDL front-end
drives, the AIDL engine that makes this package unnecessary, the newer
`sm6375` devices that ship both, the `sm7435`/`parrot` family, whose devices
ship either an AIDL engine or no engine at all, and the `sm8475`/`taro` family,
whose devices ship Face3D libraries and models but no face engine service. The split
is *not* about ArcSoft: ArcSoft is the name of the stock enrollment app
(`MotoFaceUnlockArcSoft`), not the engine.

### HIDL 1.0 face engine family

| Device | Codename | Vendor face service | Engine libraries |
| --- | --- | --- | --- |
| moto edge 20 | berlin | `face@1.0-service.faceauth` | `libFace3D_hlos.so`, `libFace3DTA.so`, `libface3d_dev.so`, from `sm7325-common` |
| moto edge (2021) | berlna | `face@1.0-service.faceauth` | `libFace3D_hlos.so`, `libFace3DTA.so`, `libface3d_dev.so`, from `sm7325-common` |
| moto edge 30 | dubai | `face@1.0-service.faceauth` | `libFace3D_hlos.so`, `libFace3DTA.so`, `libface3d_dev.so`, from `sm7325-common` |
| moto edge 40 pro | rtwo | none shipped in the RETUS/RETCN dumps | `libFace3D_hlos.so`, `libFace3DTA.so`, `libface3d_dev.so`, from `sm8550-common` |
| moto edge 30 pro | hiphi | none in the Android 12/13 dumps | `libFace3D_hlos.so`, `libFace3DTA.so`, `libface3d_dev.so` and the `face3d` model, own copy |
| moto edge 30 fusion | tundra | `face@1.0-service.faceauth` | `libFace3D_hlos.so`, `libFace3DTA.so`, `libface3d_dev.so`, from `sm7325-common` |
| moto g200 5G | xpeng | none in either Android 12 dump | `libFace3D_hlos.so`, `libFace3DTA.so`, `libface3d_dev.so`, from `sm7325-common` |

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

### `sm6375` (holi) family

| Device | Codename | Vendor face service |
| --- | --- | --- |
| moto g84 5G | bangkk | `face@1.0-service.faceauth` |
| moto edge 30 neo | miami | `face@1.0-service.faceauth` |
| moto g stylus 5G (2022) | milanf | `face@1.0-service.faceauth` |
| moto g82 5G / g71s | rhodep | `face@1.0-service.faceauth` |
| moto g50 | ibiza | `face@1.0-service.faceauth` |
| moto g stylus 5G | denver | `face@1.0-service.faceauth` |
| moto g34 5G | fogos | `face@1.0-service.faceauth` and a Tetras `face@1.0-service.face-isv` (AIDL 1) |

These seven inherit `sm6375-common` and set `TARGET_BOARD_PLATFORM := holi`. The
HIDL engine is the same 47 KB shim as the sm7325 devices, byte for byte (sha1
`94078c4af3e3d49ac030092ff2ffca6c353d8eb3`, rc service
`vendor.face-hal-1-0-default`), so this HAL fronts it unchanged. None of them
ships `libFace3D*` or `/vendor/etc/face3d`, which is the clearest evidence that
the shim is not Face3D - the Face3D libraries belong to the camera pipeline.

The gap is everything around the engine:

* No `sm6375` device list extracts the engine, its rc or the four
  `vendor.qti.hardware.secureprocessor.*@1.0` client libraries, so a build
  starts this HAL, finds no engine and exits unregistered - the state `rtwo`,
  `hiphi` and `xpeng` are in. `libcamera2ndk_vendor.so` follows the sm7325
  rule: the extracted engine lists it in `shared_libs`, so the install closure
  would bring in this tree's AIDL build.
* Their dumps ship the four secureprocessor client libraries but no
  `vendor.qti.hardware.secureprocessor@1.0` service binary, so the per-device
  service entries the sm7325 devices use do not apply.
* The dumped `libcamera2ndk_vendor.so` is the HIDL client (`NEED`s
  `android.frameworks.cameraservice.service@2.0/2.1`), while the closure above
  installs this tree's AIDL build. The `hal_face_engine` domain below grants
  `find` on `fwk_camera_hwservice`, which the dumped HIDL client needs; the AIDL
  build still fails in the vendor binder domain (see the prove-out section).
* `holi` has no `vendor_biometricsface` domain: QTI defines that type only for
  `kona`/`lahaina` and the newer SoC directories. On those the engine label
  lives in `hardware/motorola/sepolicy/qti/vendor-face-engine`, which
  `SEPolicy.mk` adds only where the type exists; on `holi` the equivalent
  `hal_face_engine` domain and label in `vendor-face-engine-holi` replace it,
  so adding the engine there no longer needs QTI's type.
* `fogos` ships the Tetras AIDL service and a framework `IFace/default`
  declaration in `system_ext/etc/vintf/manifest/face-default.xml`, so this
  package must not be installed there.

`MotoFaceUnlockArcSoft.apk` carries `libarcsoft_faceid.so` on the six devices
that ship it, so the ArcSoft prove-out below applies to them; `fogos` ships
`MotoFaceUnlock` without native libraries instead.

### AIDL engine (do not install this HAL)

| Device | Codename | Vendor face service | Engine libraries |
| --- | --- | --- | --- |
| motorola edge 50 ultra | ctwo | `face-service.face-isv` (AIDL 3) and a legacy `face@1.0-service.face` | `libFace3D_hlos.so`, `libFace3DTA.so`, `libface3d_dev.so`, `/vendor/etc/tetras`; `TETRASAI` TA |
| motorola signature | vantage | `face-service.face-isv` (AIDL 4) | `libFaceUnlock.so`, `/vendor/etc/tetras` |
| moto g34 5G | fogos | `face@1.0-service.face-isv` (AIDL 1) plus a HIDL `face@1.0-service.faceauth` | no Tetras or Face3D engine library in the dump |
| moto edge 50 fusion | cuscoi | `face-service.face-isv` (AIDL 1) | no Face3D libraries; `face-default_1.xml` declares `IFace/default` |
| moto edge 2024 | avatrn | `face-service.face-isv` (AIDL 1) | no Face3D libraries; `face-default_1.xml` declares `IFace/default` |

`ctwo` and `vantage` both ship the Tetras AIDL service, but only `vantage`
ships `libFaceUnlock.so`; `ctwo`'s dump carries the Face3D libraries and
`/vendor/etc/tetras` instead. Vantage has no ArcSoft face blobs because its face
engine is Tetras.AI; the `libarcsoft_*` libraries on that device are camera
post-processing only.

These devices ship an AIDL `IFace` that registers
`android.hardware.biometrics.face.IFace/default`. Installing this package
alongside it would make two services claim the same instance, so it must not be
added to their product.

### `sm7435` (parrot) family

`sm7435-common` devices set `TARGET_BOARD_PLATFORM := parrot`. LineageOS has two
official users, `avatrn` and `genevn`; `cuscoi` has a community tree and a dump
but no official product.

`avatrn` and `cuscoi` ship a Tetras AIDL stack like vantage's: a
`vendor/bin/hw/android.hardware.biometrics.face-service.face-isv` binary, an
init script that creates `/data/vendor/.face` and `/data/vendor/tetras_data`,
and `vendor/etc/vintf/manifest/face-default_1.xml` declaring `IFace/default`.
There is no `face@1.0-service.faceauth`, no `libFace3D*` and no
`/vendor/etc/face3d`. For `avatrn`, the current TheMuppets
`avatrn`/`sm7435-common` trees do not extract the AIDL service either, so the
official Lineage image contains neither a HIDL engine nor the stock AIDL
service. This package must not be added to either device: it drives the HIDL
engine, and if the stock AIDL service is ever extracted, the two would both
claim `IFace/default`.

`genevn` has no vendor face engine at all. Its dump carries
`MotoFaceUnlockArcSoft.apk` with `libarcsoft_faceid.so` inside the APK, but no
`face@1.0-service.faceauth`, no AIDL face service, no `libFace3D*` and no
`/vendor/etc/face3d`. Installing this package would start a service that finds
no engine, exits unregistered, and leaves the VINTF fragment advertising an
instance that never appears; the ArcSoft probe also cannot load a library that
only exists inside an APK.

The sepolicy gap is the holi one again:
`device/qcom/sepolicy_vndr/sm8450/qva/vendor/parrot` has no
`hal_biometricsface.te`, and `SEPolicy.mk` adds `vendor-face-engine` only where
that file exists and `vendor-face-engine-holi` only for `holi`, so `parrot`
gets no engine label or domain. A `parrot` device that did ship the HIDL engine
would leave it labelled `vendor_file`, with no init transition and no hwservice
- the state holi was in before `vendor-face-engine-holi`. None of the current
`sm7435` devices is such a device, so nothing breaks today, but a HIDL-engine
`parrot` device needs a parrot equivalent of the holi domain first.

One related caveat: `hardware/motorola/sepolicy/qti/vendor/file_contexts`
labels `face-service.face-isv` as `hal_face_isv_exec` on every device. If the
stock Tetras service is extracted on `avatrn`/`cuscoi`, it would run under the
domain written for vantage, which creates the same two data directories, but
that path has not been tested on `parrot`.

### `sm8475` (taro) family

`sm8475-common` devices set `TARGET_BOARD_PLATFORM := taro`. LineageOS has
three official users, `bronco` (ThinkPhone), `eqs` (edge 30 ultra) and `zeekr`
(Razr 40 Ultra); `hiphi` (edge 30 pro) inherits the same tree in this
repository but is not in Hudson's current device list. `zeekr` has only a
`lineage-23.2` device and vendor branch, so it is not a 24.0 target.

Their dumps carry the Face3D libraries, the
`/vendor/etc/face3d/qcnn_concat_file_model-0324_2_encrypted` model and
`MotoFaceUnlockArcSoft.apk` with `libarcsoft_faceid.so` inside the APK, but no
`face@1.0-service.faceauth`, no AIDL face service and no VINTF `IFace/default`
declaration. The current TheMuppets `bronco`/`eqs` 24.0 trees and the `zeekr`
23.2 tree likewise ship the Face3D libraries and model but no engine, as does
the local `hiphi` vendor tree. This package would therefore start, find no
`IBiometricsFace` and exit unregistered, leaving a VINTF fragment that
advertises an instance which never appears; the ArcSoft probe also cannot load
a library that only exists inside an APK. It must not be added unless an engine
binary and its rc are found in a matching dump.

Unlike `parrot`, the policy side is already in place:
`device/qcom/sepolicy_vndr/sm8450/qva/vendor/taro/hal_biometricsface.te` defines
`vendor_biometricsface_exec`, and `SEPolicy.mk` therefore adds
`vendor-face-engine` on `taro`. The missing piece is the engine and its init
script, not the label or domain. There is also no AIDL face service to conflict
with, so the failure mode is a dead advertised sensor rather than a duplicate
`IFace/default`.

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
`file_contexts`. That type is QTI's and only exists on the SoCs whose qva policy
defines it, so the label lives in
`hardware/motorola/sepolicy/qti/vendor-face-engine` and `SEPolicy.mk` adds that
directory only there. `holi` (the `sm6375` family) has no such type; it gets
the equivalent `hal_face_engine` domain and label from
`hardware/motorola/sepolicy/qti/vendor-face-engine-holi`, which `SEPolicy.mk`
adds on that platform. No other per-device sepolicy or product rule is needed.
The engine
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
`libhidlbase`, `libui`, `libion` and the rest — are shipped by the common
device trees. `libcamera2ndk_vendor.so`, which is also in that `DT_NEEDED`
list, is the exception: no blob list in this tree provides it except
`hiphi`'s HIDL prebuilt. On `berlin`, `berlna`, `dubai` and `tundra` it
arrives through the install closure of prebuilts that list it in
`shared_libs` (`libface3d_dev` in `sm7325-common`, and the extracted engine),
which resolves to this tree's AIDL build in `frameworks/av/camera/ndk` - the
same resolution as vantage. The engine therefore starts, and it is its
capture that fails, for the binder-domain reason in the prove-out section.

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

The `sm6375` family is the proof that the shim is not Face3D: it ships no
Face3D library and no `/vendor/etc/face3d` directory, yet runs the same
byte-identical shim. Describing that engine as a "Qualcomm Face3D HIDL shim",
as this repository's sepolicy comment used to, was wrong.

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
| bronco, eqs, zeekr, hiphi | no | `qcnn_concat_file_model-0324_2_encrypted` | no |
| rtwo | no | no | no |
| xpeng | no | no | yes |
| bangkk, miami, milanf, rhodep, ibiza, denver | yes, same binary | no | libraries only |
| fogos | yes, same binary + AIDL `face-isv` | no | libraries only |
| avatrn | AIDL `face-isv` only | no | yes |
| cuscoi | AIDL `face-isv` only | no | yes |
| genevn | no | no | yes |

`libraries only` means the four secureprocessor client libraries ship but the
`vendor.qti.hardware.secureprocessor@1.0` service binary does not.

`bronco`, `eqs`, `zeekr`, `hiphi`, `rtwo`, `xpeng` and `genevn` have neither
the HIDL engine binary nor its init script, so none of those products installs
this package: with no `IBiometricsFace` to talk to, the service would exit
immediately and its VINTF fragment would advertise an instance that never
appears. Face unlock on them
needs a dump that ships the engine (or a verified copy of the engine and its
script from a matching Motorola build) before the package can be added. `rtwo`
additionally has no `/vendor/etc/face3d` directory, so even a native Face3D
backend would have no models to load. `avatrn` and `cuscoi` are different: they
do ship a face engine, but it is the AIDL one, so this package is the wrong
front-end and must not be installed.

### Dumps with a face engine this repository does not target

The dumps also ship face services for devices this repository has no tree for,
so the tables above do not cover them. They are listed so the audit can tell an
unported dump from a regression: a dump that ships a face service and appears
in neither a table nor this list fails the audit.

* the HIDL 1.0 shim, `face@1.0-service.faceauth`: `corfur`, `cypfq`, `penang`,
  `pnangn`, `rhodec`, `rhodei`.
* the Tetras AIDL engine, `face-service.face-isv`: `aito`, `avr`, `blanc`,
  `cusco`, `cybert`, `kansas`, `leap`, `lhotse`, `malmo`, `masera`, `merc`,
  `mumba`, `naples`, `nevada`, `paros`, `roadstr`, `scout`, `sydnyl`, `vegas`,
  `vienna`, `wukong`.
* the Tetras AIDL engine and a legacy `face@1.0-service.face`: `arcfox`,
  `marvel`, `stkhlm`.
* vendor face services outside `android.hardware.biometrics`: `cancun`,
  `cyprus64`, `lion`, `m170`, `penangf`.
* the Tinno face unlock HAL, `vendor.tinno.hardware.faceunlock@1.0-service`:
  `pokerp`.

### Engines behind those dumps

The audit records the engine behind each of those services too, so an engine
that is neither Face3D nor Tetras is not silently missed. Spreadtrum's face ID
engine (`libsprdfaceid.so`) and its Trusty bridge (`libfaceid_ca.so`) ship in
`vendor/lib` on `cancun`, `cyprus64`, `lion` and `m170`; Megvii's unlock engine
(`libMegviiUnlock.so` with `libmegface.so` and `libmegface-new.so`) ships on
`pokerp` behind its `vendor.tinno.hardware.faceunlock@1.0-service`; and
ArcSoft's face ID SDK (`libarcsoft_faceid.so`) sits in `vendor/lib64` on
`penangf`, `hawaiip`, `hawaiipl` and `java`, where on `penangf` the MediaTek
face service links it directly instead of the stock app loading it from its
own APK. The face detection, analysis and pose libraries those dumps also
carry (`libFaceDetectV3*`, `libfacealgapi.so`, `libfaceanalyze_SDK.so`,
`libfacepose.so`) are camera-pipeline stages, not engines, and the audit
leaves them out. None of these devices is one this repository targets, and
none of them ships `libFace3D*`, so the tables above are unaffected.

## Integration

Add the package to the product that has the HIDL face service:

```make
PRODUCT_PACKAGES += \
    android.hardware.biometrics.face-service.motorola
```

The VINTF fragment is installed by the package; the device no longer needs a
HIDL face entry in its manifest. The vendor service is still started by its own
`/vendor/etc/init` script, and the HAL finds it through `hwservicemanager`.

The AIDL service's sepolicy domain and executable label live in
`hardware/motorola/sepolicy/qti/vendor`, so no per-device sepolicy is needed for
it. The vendor engine's label is separate: `vendor-face-engine` on platforms whose
QTI policy defines `vendor_biometricsface_exec`, and `vendor-face-engine-holi`
with the equivalent `hal_face_engine` domain on `holi`. On `parrot` (the
`sm7435` family) QTI defines neither type and `SEPolicy.mk` currently adds no
engine label at all; see the `sm7435` section.

The framework already runs face in AIDL mode on these devices because
`config_biometric_sensors` has no face entry, so no overlay change is required.

### ArcSoft FaceID prove-out

`arcfi::probe()` loads `libarcsoft_faceid.so` at runtime (never at link time, so
the devices without the blob keep starting) and logs `ARC_FI_GetVersion`,
`ARC_FI_Init`, `ARC_FI_SetProcessDataType`, `ARC_FI_SetDeviceUniqueTag` and one
`ARC_FI_DetectFace` call under the `face-motorola-arcfi` log tag, on a synthetic
NV21 frame. Nothing is registered and no template is stored.

The probe takes no live frame. `camera2ndk_vendor` looks up
`android.frameworks.cameraservice.service.ICameraService/default`, which belongs
to `cameraserver` and not to the camera provider: a vendor binary resolves
`AServiceManager_*` through `/dev/vndbinder`, so it never sees that instance,
and `cameraserver`'s policy has no `binder_call()` into any vendor domain, so
its `ICameraDeviceCallback` transactions could not come back into this domain
either. Taking a frame straight from the provider
(`android.hardware.camera.provider.ICameraProvider` / `ICameraDevice`) is the
route vendor policy covers - the provider instance is `hal_camera_service` and
`hal_camera.te` already grants the provider-to-client direction - but it means
owning the buffer allocation, stream configuration and capture result plumbing,
so the probe proves the SDK call path on a synthetic frame first.

The vendor engine this HAL fronts has the same limit: for vantage,
`libcamera2ndk_vendor` is this tree's AIDL build in `frameworks/av/camera/ndk`,
and because the engine prebuilt lists it in `shared_libs` the Make install
closure puts it in the vendor image along with the prebuilt, so the HAL starts
and registers - it is capture that fails.

It does not run at boot. The probe is the `vendor.face-arcprobe-motorola`
oneshot service, disabled until asked for, so it can be repeated as often as
needed:

```
adb root && adb shell setprop ctl.start vendor.face-arcprobe-motorola
adb logcat -s face-motorola-arcfi
```

The verdict answers whether the SDK runs at all on this device: `0` or a
`0x70xx` MERR code both mean the handle, the `ArcImage` layout and the call were
accepted (the synthetic frame has no face, so a MERR is the expected answer); a
crash or a missing symbol is the only failure. It does not tell us whether the
SDK accepts what rtwo's camera produces - that needs the provider level capture
above.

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
  service, such as the `rtwo` dumps above or the `sm6375` family, and would
  require the proprietary
  Face3D command-ticket and SCVE image ABI. On `rtwo` it would still have no
  models to load: the dumps ship no `/vendor/etc/face3d`.

## Layout

```
Face.cpp, Face.h    IFace: sensor props and session creation
Session.cpp, .h     ISession: AIDL lifecycle, lockout and enrollment callbacks
HidlFace.cpp, .h    client for the vendor HIDL 1.0 face service
Mapping.h           HIDL/AIDL enum mapping and hw_auth_token serialization
service.cpp         service entry point
ArcFiProbe.cpp, .h  log-only prove-out of the ArcSoft FaceID SDK rtwo's stock app ships
```

The AIDL plumbing follows the shape of the OnePlus face HAL
(`hardware/oneplus/aidl/face`) so the two can be compared.
