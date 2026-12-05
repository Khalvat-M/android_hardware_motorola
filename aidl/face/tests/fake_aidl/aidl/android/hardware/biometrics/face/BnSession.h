#pragma once
#include "../../../../../ndkfake.h"
namespace aidl::android::hardware::biometrics::face {
enum class Error:int8_t{UNKNOWN,HW_UNAVAILABLE,UNABLE_TO_PROCESS,TIMEOUT,NO_SPACE,CANCELED,UNABLE_TO_REMOVE,VENDOR,REENROLL_REQUIRED};
enum class AcquiredInfo:int8_t{UNKNOWN,GOOD,NOT_DETECTED=12};
enum class Feature:int8_t{REQUIRE_ATTENTION};
enum class EnrollmentType:int8_t{DEFAULT};
enum class FaceSensorType:int8_t{UNKNOWN,RGB};
struct EnrollmentStageConfig{};
struct BaseFrame{AcquiredInfo acquiredInfo{}; int32_t vendorCode=0;};
struct EnrollmentFrame{BaseFrame data;};
struct AuthenticationFrame{BaseFrame data;};
struct AuthenticateSuccess{int32_t enrollmentId=0; aidl::android::hardware::keymaster::HardwareAuthToken hat;};
struct FaceEnrollOptions{aidl::android::hardware::keymaster::HardwareAuthToken hardwareAuthToken; EnrollmentType enrollmentType{}; std::vector<Feature> features; std::optional<aidl::android::hardware::common::NativeHandle> nativeHandlePreview;};
struct SensorProps{common::CommonProps commonProps; FaceSensorType sensorType; bool halControlsPreview; bool supportsDetectInteraction;};
struct ISessionCallback{ virtual ~ISessionCallback()=default;
 virtual ndk::ScopedAStatus onChallengeGenerated(int64_t)=0; virtual ndk::ScopedAStatus onChallengeRevoked(int64_t)=0;
 virtual ndk::ScopedAStatus onError(Error,int32_t)=0; virtual ndk::ScopedAStatus onEnrollmentProgress(int32_t,int32_t)=0;
 virtual ndk::ScopedAStatus onAuthenticationSucceeded(int32_t,const aidl::android::hardware::keymaster::HardwareAuthToken&)=0;
 virtual ndk::ScopedAStatus onAuthenticationSucceededWithResult(const AuthenticateSuccess&)=0;
 virtual ndk::ScopedAStatus onAuthenticationFailed()=0; virtual ndk::ScopedAStatus onLockoutTimed(int64_t)=0;
 virtual ndk::ScopedAStatus onLockoutPermanent()=0; virtual ndk::ScopedAStatus onLockoutCleared()=0;
 virtual ndk::ScopedAStatus onEnrollmentsEnumerated(const std::vector<int32_t>&)=0; virtual ndk::ScopedAStatus onEnrollmentsRemoved(const std::vector<int32_t>&)=0;
 virtual ndk::ScopedAStatus onFeaturesRetrieved(const std::vector<Feature>&)=0; virtual ndk::ScopedAStatus onAuthenticatorIdRetrieved(int64_t)=0;
 virtual ndk::ScopedAStatus onAuthenticatorIdInvalidated(int64_t)=0; virtual ndk::ScopedAStatus onSessionClosed()=0;
 virtual ndk::ScopedAStatus onAuthenticationFrame(const AuthenticationFrame&)=0; virtual ndk::ScopedAStatus onEnrollmentFrame(const EnrollmentFrame&)=0; };
struct ISession{ virtual ~ISession()=default; };
struct BnSession: ISession {
 virtual ndk::ScopedAStatus generateChallenge()=0; virtual ndk::ScopedAStatus revokeChallenge(int64_t)=0;
 virtual ndk::ScopedAStatus getEnrollmentConfig(EnrollmentType,std::vector<EnrollmentStageConfig>*)=0;
 virtual ndk::ScopedAStatus enroll(const aidl::android::hardware::keymaster::HardwareAuthToken&,EnrollmentType,const std::vector<Feature>&,const std::optional<aidl::android::hardware::common::NativeHandle>&,std::shared_ptr<common::ICancellationSignal>*)=0;
 virtual ndk::ScopedAStatus authenticate(int64_t,std::shared_ptr<common::ICancellationSignal>*)=0;
 virtual ndk::ScopedAStatus detectInteraction(std::shared_ptr<common::ICancellationSignal>*)=0;
 virtual ndk::ScopedAStatus enumerateEnrollments()=0; virtual ndk::ScopedAStatus removeEnrollments(const std::vector<int32_t>&)=0;
 virtual ndk::ScopedAStatus getFeatures()=0; virtual ndk::ScopedAStatus setFeature(const aidl::android::hardware::keymaster::HardwareAuthToken&,Feature,bool)=0;
 virtual ndk::ScopedAStatus getAuthenticatorId()=0; virtual ndk::ScopedAStatus invalidateAuthenticatorId()=0;
 virtual ndk::ScopedAStatus resetLockout(const aidl::android::hardware::keymaster::HardwareAuthToken&)=0; virtual ndk::ScopedAStatus close()=0;
 virtual ndk::ScopedAStatus authenticateWithContext(int64_t,const common::OperationContext&,std::shared_ptr<common::ICancellationSignal>*)=0;
 virtual ndk::ScopedAStatus enrollWithContext(const aidl::android::hardware::keymaster::HardwareAuthToken&,EnrollmentType,const std::vector<Feature>&,const std::optional<aidl::android::hardware::common::NativeHandle>&,const common::OperationContext&,std::shared_ptr<common::ICancellationSignal>*)=0;
 virtual ndk::ScopedAStatus detectInteractionWithContext(const common::OperationContext&,std::shared_ptr<common::ICancellationSignal>*)=0;
 virtual ndk::ScopedAStatus onContextChanged(const common::OperationContext&)=0;
 virtual ndk::ScopedAStatus enrollWithOptions(const FaceEnrollOptions&,std::shared_ptr<common::ICancellationSignal>*)=0; };
struct BnFace { static constexpr const char* descriptor="android.hardware.biometrics.face.IFace"; virtual ~BnFace()=default;
 virtual ndk::ScopedAStatus getSensorProps(std::vector<SensorProps>*)=0;
 virtual ndk::ScopedAStatus createSession(int32_t,int32_t,const std::shared_ptr<ISessionCallback>&,std::shared_ptr<ISession>*)=0; };
}
