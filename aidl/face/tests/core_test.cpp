/*
 * SPDX-FileCopyrightText: 2026 The LineageOS Project
 * SPDX-License-Identifier: Apache-2.0
 *
 * Host tests for the portable core. The fake SDK enforces the ABI facts that
 * were recovered from the vendor binaries: call order, the 24-byte register
 * record shape, "register appends, nullptr clears", SDK-owned feature buffers.
 */

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>
#include <vector>

#include <sys/stat.h>
#include <unistd.h>

#include "../core/ArcEngine.h"
#include "../core/Nv21.h"
#include "../core/Policy.h"
#include "../core/TemplateStore.h"
#include "FakeSdk.h"

using namespace motoface;
using namespace motoface::arc;

static int gFailures = 0;
#define CHECK(cond)                                                              \
    do {                                                                         \
        if (!(cond)) {                                                           \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);      \
            gFailures++;                                                         \
        }                                                                        \
    } while (0)

namespace {

using namespace fake;

std::string join(const std::vector<std::string>& v) {
    std::string s;
    for (auto& x : v) s += (s.empty() ? "" : ",") + x;
    return s;
}

void testOpenOrder() {
    Rig r;
    CHECK(r.engine->open("0123456789abcdef0123456789abcdef", {}));
    CHECK(join(r.sdk->calls) == "init:1,tag,type:1");
    CHECK(r.sdk->tag == "0123456789abcdef0123456789abcdef");

    Rig r2;
    std::vector<FeatureBlob> t = {FeatureBlob(100, 7)};
    CHECK(r2.engine->open("tag-tag", t));
    // templates are registered after the tag and before the data type
    CHECK(join(r2.sdk->calls) == "init:1,tag,clear,register:1,type:1");
    CHECK(!r2.sdk->badRecord);
    CHECK(r2.engine->hasTemplates());

    Rig r3;
    CHECK(!r3.engine->open("", {}));                     // empty tag
    CHECK(!r3.engine->open(std::string(129, 'x'), {}));  // SDK rejects > 128
}

void testEnrollment() {
    Rig r;
    CHECK(r.engine->open("tagtagtag", {}));
    r.engine->beginEnrollment();
    r.sdk->calls.clear();

    Nv21Frame noFace = makeFrame(0, 5);
    CHECK(r.engine->enrollFrame(noFace).state == EnrollState::NoFace);

    for (int i = 1; i <= 20; i++) {
        Nv21Frame f = makeFrame(1, 5);
        EnrollResult res = r.engine->enrollFrame(f);
        CHECK(res.state == EnrollState::NeedMore);
        CHECK(res.framesAccepted == i);
    }
    CHECK(!r.engine->hasTemplates());

    Nv21Frame last = makeFrame(1, 5);
    EnrollResult done = r.engine->enrollFrame(last);
    CHECK(done.state == EnrollState::Completed);
    CHECK(done.features.size() == 2);          // the null slot was skipped
    CHECK(done.features[0].size() == 100 && done.features[1].size() == 200);
    CHECK(done.features[0][0] == 5);
    CHECK(r.engine->hasTemplates());
    CHECK(r.sdk->db.size() == 2);
    CHECK(!r.sdk->badRecord);

    // clear precedes register; engine keeps nothing pointing at SDK memory
    std::string c = join(r.sdk->calls);
    CHECK(c.find("clear,register:2") != std::string::npos);
    r.sdk->featureBufA.assign(100, 0xEE);
    CHECK(done.features[0][0] == 5);
}

void testEnrollSdkStatuses() {
    Rig r;
    CHECK(r.engine->open("tagtagtag", {}));
    r.engine->beginEnrollment();
    r.sdk->extractRc = kNoMatch;
    Nv21Frame f = makeFrame(1, 5);
    EnrollResult a = r.engine->enrollFrame(f);
    CHECK(a.state == EnrollState::NeedMore);
    CHECK(a.framesAccepted == 1);  // 0x700d still counts as a processed frame

    r.sdk->extractRc = 0x7003;
    EnrollResult b = r.engine->enrollFrame(f);
    CHECK(b.state == EnrollState::Error);
    CHECK(b.sdkStatus == 0x7003);
    CHECK(b.framesAccepted == 1);  // errors do not count

    // a failed registration restores the previous database
    Rig r2;
    CHECK(r2.engine->open("tagtagtag", {FeatureBlob(50, 9)}));
    r2.engine->beginEnrollment();
    r2.sdk->registerRc = 0x7010;
    EnrollResult last;
    for (int i = 0; i < 21; i++) {
        Nv21Frame g = makeFrame(1, 5);
        last = r2.engine->enrollFrame(g);
    }
    CHECK(last.state == EnrollState::Error);
}

void testAuthentication() {
    Rig r;
    CHECK(r.engine->open("tagtagtag", {FeatureBlob(100, 5)}));
    Nv21Frame same = makeFrame(1, 5), other = makeFrame(1, 9), none = makeFrame(0, 5);
    CHECK(r.engine->authenticateFrame(same).verdict == AuthVerdict::Match);
    CHECK(r.engine->authenticateFrame(other).verdict == AuthVerdict::NoMatch);
    CHECK(r.engine->authenticateFrame(none).verdict == AuthVerdict::NoFace);

    // strict flag mode: rc==0 with flag==0 is rejected
    EngineConfig strict;
    strict.requireMatchFlag = true;
    Rig s(strict);
    CHECK(s.engine->open("tagtagtag", {FeatureBlob(100, 5)}));
    s.sdk->recognizeFlag = 0;
    CHECK(s.engine->authenticateFrame(same).verdict == AuthVerdict::NoMatch);
    s.sdk->recognizeFlag = 1;
    CHECK(s.engine->authenticateFrame(same).verdict == AuthVerdict::Match);

    // lenient (vendor-compatible) default accepts on the return code alone
    Rig l;
    CHECK(l.engine->open("tagtagtag", {FeatureBlob(100, 5)}));
    l.sdk->recognizeFlag = 0;
    CHECK(l.engine->authenticateFrame(same).verdict == AuthVerdict::Match);

    // no templates, bad frame
    Rig e;
    CHECK(e.engine->open("tagtagtag", {}));
    CHECK(e.engine->authenticateFrame(same).verdict == AuthVerdict::Error);
    Nv21Frame bad;
    CHECK(r.engine->authenticateFrame(bad).verdict == AuthVerdict::Error);
}

void testNv21() {
    const int w = 8, h = 6, cw = w / 2, ch = h / 2;
    // Reference image
    std::vector<uint8_t> Y(w * h), U(cw * ch), V(cw * ch);
    for (int i = 0; i < w * h; i++) Y[i] = static_cast<uint8_t>(i);
    for (int i = 0; i < cw * ch; i++) U[i] = static_cast<uint8_t>(100 + i);
    for (int i = 0; i < cw * ch; i++) V[i] = static_cast<uint8_t>(200 + i);
    std::vector<uint8_t> expected = Y;
    for (int i = 0; i < cw * ch; i++) {
        expected.push_back(V[i]);
        expected.push_back(U[i]);
    }

    // 1) tightly packed planar (pixelStride 1)
    {
        Nv21Frame out;
        YuvPlane y{Y.data(), Y.size(), w, 1}, u{U.data(), U.size(), cw, 1},
                v{V.data(), V.size(), cw, 1};
        CHECK(yuv420ToNv21(y, u, v, w, h, &out));
        CHECK(out.data == expected && out.valid());
    }
    // 2) padded rows + interleaved chroma (pixelStride 2), shared buffer like
    //    an Image whose U and V planes alias one VU buffer
    {
        const int yRow = w + 5, cRow = w + 3;
        std::vector<uint8_t> yb(yRow * h, 0xAA), cb(cRow * ch, 0xBB);
        for (int r = 0; r < h; r++)
            for (int c = 0; c < w; c++) yb[r * yRow + c] = Y[r * w + c];
        for (int r = 0; r < ch; r++)
            for (int c = 0; c < cw; c++) {
                cb[r * cRow + 2 * c] = V[r * cw + c];      // V first, as NV21
                cb[r * cRow + 2 * c + 1] = U[r * cw + c];
            }
        YuvPlane y{yb.data(), yb.size(), yRow, 1};
        YuvPlane v{cb.data(), cb.size(), cRow, 2};
        YuvPlane u{cb.data() + 1, cb.size() - 1, cRow, 2};
        Nv21Frame out;
        CHECK(yuv420ToNv21(y, u, v, w, h, &out));
        CHECK(out.data == expected);
    }
    // 3) rejects inconsistent geometry instead of reading out of bounds
    {
        Nv21Frame out;
        YuvPlane y{Y.data(), Y.size(), w, 1}, u{U.data(), U.size(), cw, 1},
                v{V.data(), V.size(), cw, 1};
        CHECK(!yuv420ToNv21(y, u, v, 7, 6, &out));    // odd width
        YuvPlane shortY{Y.data(), Y.size() - 1, w, 1};
        CHECK(!yuv420ToNv21(shortY, u, v, w, h, &out));
        YuvPlane bigStride{U.data(), U.size(), cw * 3, 1};
        CHECK(!yuv420ToNv21(y, bigStride, v, w, h, &out));
        YuvPlane nul{nullptr, 0, cw, 1};
        CHECK(!yuv420ToNv21(y, nul, v, w, h, &out));
        CHECK(out.data.empty());
    }
}

std::string tmpDir() {
    char tmpl[] = "/tmp/face_test_XXXXXX";
    char* d = mkdtemp(tmpl);
    return d ? std::string(d) + "/user0" : "";
}

void testStore() {
    std::string dir = tmpDir();
    TemplateStore store(dir);
    CHECK(store.ensureDirectory());
    std::string err;
    CHECK(!store.load(&err).has_value() && err.empty());  // nothing enrolled

    StoredFace face;
    face.enrollmentId = TemplateStore::randomEnrollmentId();
    CHECK(face.enrollmentId > 0);
    face.features = {FeatureBlob(100, 1), FeatureBlob(3000, 2)};
    CHECK(store.save(face));
    auto loaded = store.load(&err);
    CHECK(loaded.has_value());
    CHECK(loaded->enrollmentId == face.enrollmentId && loaded->features == face.features);

    // corruption anywhere is detected
    std::string file = dir + "/face.bin";
    FILE* f = fopen(file.c_str(), "r+b");
    CHECK(f != nullptr);
    fseek(f, 50, SEEK_SET);
    int c = fgetc(f);
    fseek(f, 50, SEEK_SET);
    fputc(c ^ 0x40, f);
    fclose(f);
    err.clear();
    CHECK(!store.load(&err).has_value() && !err.empty());

    // truncation
    CHECK(truncate(file.c_str(), 20) == 0);
    err.clear();
    CHECK(!store.load(&err).has_value() && !err.empty());

    // rejects nonsense on save
    StoredFace bad;
    CHECK(!store.save(bad));
    bad.enrollmentId = 1;
    bad.features = {FeatureBlob()};
    CHECK(!store.save(bad));

    // tag is stable, hex, 32 chars, 0600
    bool created = false;
    std::string t1 = store.loadOrCreateDeviceTag(&created);
    CHECK(created && t1.size() == 32);
    std::string t2 = store.loadOrCreateDeviceTag(&created);
    CHECK(!created && t1 == t2);
    struct stat st{};
    CHECK(stat((dir + "/device_tag").c_str(), &st) == 0 && (st.st_mode & 0777) == 0600);
    CHECK(stat(dir.c_str(), &st) == 0 && (st.st_mode & 0777) == 0700);

    // lockout record
    CHECK(store.saveLockout({7, false}));
    LockoutRecord lr = store.loadLockout();
    CHECK(lr.failures == 7 && !lr.permanent);
    CHECK(store.saveLockout({20, true}));
    lr = store.loadLockout();
    CHECK(lr.failures == 20 && lr.permanent);
    CHECK(store.remove());
    CHECK(!store.load(&err).has_value());
}

void testLockout() {
    LockoutTracker t;
    int64_t rem = 0;
    int64_t now = 1000;
    for (int i = 0; i < 4; i++) CHECK(t.recordFailure(now, &rem) == LockoutTracker::State::None);
    CHECK(t.recordFailure(now, &rem) == LockoutTracker::State::Timed);
    CHECK(rem == 30000);
    CHECK(t.state(now + 29999) == LockoutTracker::State::Timed);
    CHECK(t.state(now + 30000) == LockoutTracker::State::None);
    for (int i = 5; i < 19; i++) t.recordFailure(now + 100000, nullptr);
    CHECK(!t.permanent());
    CHECK(t.recordFailure(now + 100000) == LockoutTracker::State::Permanent);
    CHECK(t.state(now + 99999999) == LockoutTracker::State::Permanent);
    t.recordSuccess();
    CHECK(t.permanent());  // a match cannot clear a permanent lockout
    t.reset();
    CHECK(!t.permanent() && t.failures() == 0);

    LockoutTracker r;
    r.restore(25, false);
    CHECK(r.permanent());  // restored counter past the threshold is permanent
    LockoutTracker s;
    s.recordFailure(0);
    s.recordSuccess();
    CHECK(s.failures() == 0);
}

void testChallenge() {
    ChallengeManager m;
    AuthTokenView hat;
    hat.authenticatorType = ChallengeManager::kAuthenticatorPassword;
    hat.mac.assign(32, 1);
    std::string why;
    CHECK(!m.validate(hat, 0, &why));  // none outstanding
    int64_t ch = m.generate(1000);
    CHECK(ch != 0);
    hat.challenge = ch;
    CHECK(m.validate(hat, 2000, &why));
    hat.challenge = ch + 1;
    CHECK(!m.validate(hat, 2000, &why) && why == "challenge mismatch");
    hat.challenge = ch;
    hat.authenticatorType = 2;
    CHECK(!m.validate(hat, 2000, &why));
    hat.authenticatorType = 1;
    hat.mac.resize(31);
    CHECK(!m.validate(hat, 2000, &why));
    hat.mac.assign(32, 1);
    CHECK(!m.validate(hat, 1000 + ChallengeManager::kChallengeTimeoutMs + 1, &why));
    m.revoke(ch);
    CHECK(!m.validate(hat, 2000, &why));
    int64_t a = m.generate(0), b = m.generate(0);
    CHECK(a != b);  // fresh randomness each time
}

void testAuthAttempt() {
    auto res = [](AuthVerdict v) {
        AuthResult r;
        r.verdict = v;
        return r;
    };
    using A = AuthAttempt::Action;
    {
        AuthAttempt a(0);
        CHECK(a.onResult(res(AuthVerdict::NoFace), 100) == A::Continue);
        CHECK(a.onResult(res(AuthVerdict::Match), 200) == A::Succeed);
    }
    {
        AuthAttempt a(0);
        CHECK(a.onResult(res(AuthVerdict::NoMatch), 100) == A::Continue);
        CHECK(a.onResult(res(AuthVerdict::NoMatch), 200) == A::Continue);
        CHECK(a.onResult(res(AuthVerdict::NoMatch), 300) == A::Reject);
    }
    {
        AuthAttempt a(0);
        CHECK(a.onTick(4999) == A::Continue);
        CHECK(a.onTick(5000) == A::Timeout);  // never saw a face: not a failure
    }
    {
        AuthAttempt a(0);
        a.onResult(res(AuthVerdict::NoMatch), 100);
        CHECK(a.onResult(res(AuthVerdict::NoFace), 5000) == A::Reject);  // saw a wrong face
    }
}

}  // namespace

int main() {
    testOpenOrder();
    testEnrollment();
    testEnrollSdkStatuses();
    testAuthentication();
    testNv21();
    testStore();
    testLockout();
    testChallenge();
    testAuthAttempt();
    if (gFailures == 0) printf("ALL TESTS PASSED\n");
    else printf("%d FAILURE(S)\n", gFailures);
    return gFailures == 0 ? 0 : 1;
}
