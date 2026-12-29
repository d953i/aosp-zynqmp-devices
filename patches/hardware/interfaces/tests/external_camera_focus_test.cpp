// Copyright (C) 2026 Dmitriy Ivashin
// SPDX-License-Identifier: Apache-2.0
//
// Test of the external camera HAL's focus class (patches/hardware/interfaces 0007, ExternalCameraFocus.h) with a
// stand-in for the d9isp driver's focus controls. On the host:
//   g++ -std=c++17 -Wall -Wextra -fsanitize=address,undefined -I<hardware/interfaces/camera/device/default>
//       -I<system/media/camera/include> -I<system/core/libcutils/include> -o t external_camera_focus_test.cpp && ./t
#include "ExternalCameraFocus.h"

#include <cstdio>
#include <map>
#include <string>
#include <vector>

using F = android::hardware::camera::device::implementation::ExternalCameraFocus;

static int gFails;
#define CHECK(c)                                                    \
    do {                                                            \
        if (!(c)) {                                                 \
            printf("  %s:%d: %s\n", __func__, __LINE__, #c);        \
            gFails++;                                               \
        }                                                           \
    } while (0)

// what the driver does with the controls (d9isp-af.c)
struct Isp {
    std::string driver = "d9isp";
    bool lens = true, block = true;
    int max = 4095, pos = 700;
    int autoOn = 1, lock = 0, win[3] = {50, 50, 50};
    int busy = 0;               // measurements left of a scan
    bool reached = false, failed = false, flat = false, streaming = true;
    int scans = 0, writes = 0;

    void scan() { busy = 5; reached = failed = false; scans++; }
    void frame() {
        if (busy && --busy == 0) { flat ? failed = true : reached = true; pos = 2048; }
    }
    void sceneChange() { if (autoOn && !lock && !busy) scan(); }

    bool known(uint32_t id) const {
        if (id == V4L2_CID_FOCUS_ABSOLUTE) return true;
        return block && (id == V4L2_CID_FOCUS_AUTO || id == V4L2_CID_AUTO_FOCUS_START || id == V4L2_CID_AUTO_FOCUS_STOP ||
                         id == V4L2_CID_AUTO_FOCUS_STATUS || id == V4L2_CID_3A_LOCK || id == F::kCidWindowSize ||
                         id == F::kCidWindowX || id == F::kCidWindowY);
    }
    int operator()(unsigned long req, void* arg) {
        if (req == VIDIOC_QUERYCAP) {
            strcpy(reinterpret_cast<char*>(static_cast<v4l2_capability*>(arg)->driver), driver.c_str());
            return 0;
        }
        if (req == VIDIOC_QUERYCTRL) {
            auto* q = static_cast<v4l2_queryctrl*>(arg);
            if (!known(q->id)) { errno = EINVAL; return -1; }
            q->minimum = 0;
            q->maximum = q->id == V4L2_CID_FOCUS_ABSOLUTE ? max : q->id == V4L2_CID_3A_LOCK ? 4 : 100;
            if (!lens && (q->id == V4L2_CID_FOCUS_ABSOLUTE || q->id == V4L2_CID_FOCUS_AUTO)) q->flags = V4L2_CTRL_FLAG_GRABBED;
            return 0;
        }
        auto* cs = static_cast<v4l2_ext_controls*>(arg);
        std::map<uint32_t, int> c;
        for (unsigned i = 0; i < cs->count; i++) {
            if (!known(cs->controls[i].id)) { errno = EINVAL; return -1; }
            c[cs->controls[i].id] = cs->controls[i].value;
        }
        if (req == VIDIOC_G_EXT_CTRLS) {
            for (unsigned i = 0; i < cs->count; i++) {
                auto& e = cs->controls[i];
                if (e.id == V4L2_CID_FOCUS_ABSOLUTE) e.value = pos;
                if (e.id == V4L2_CID_AUTO_FOCUS_STATUS)
                    e.value = busy ? V4L2_AUTO_FOCUS_STATUS_BUSY : failed ? V4L2_AUTO_FOCUS_STATUS_FAILED
                              : reached ? V4L2_AUTO_FOCUS_STATUS_REACHED : V4L2_AUTO_FOCUS_STATUS_IDLE;
            }
            return 0;
        }
        if (req != VIDIOC_S_EXT_CTRLS) { errno = ENOTTY; return -1; }
        writes++;
        if (c.count(F::kCidWindowSize)) {
            if (c[F::kCidWindowSize] < 10 || c.size() != 3) { errno = ERANGE; return -1; }
            const int n[3] = {c[F::kCidWindowSize], c[F::kCidWindowX], c[F::kCidWindowY]};
            if (!std::equal(n, n + 3, win) && autoOn && streaming) scan();  // V4L2 skips unchanged values
            std::copy(n, n + 3, win);
        }
        if (c.count(V4L2_CID_FOCUS_AUTO)) {
            int on = c[V4L2_CID_FOCUS_AUTO];
            if (on && !autoOn) scan();
            if (!on) busy = 0;
            autoOn = on;
        }
        if (c.count(V4L2_CID_FOCUS_ABSOLUTE) && (!block || !autoOn)) {
            busy = 0;
            if (pos != c[V4L2_CID_FOCUS_ABSOLUTE]) reached = failed = false;
            pos = c[V4L2_CID_FOCUS_ABSOLUTE];
        }
        if (c.count(V4L2_CID_3A_LOCK)) lock = c[V4L2_CID_3A_LOCK];
        if (c.count(V4L2_CID_AUTO_FOCUS_START)) { if (!streaming) { errno = EBUSY; return -1; } scan(); }
        if (c.count(V4L2_CID_AUTO_FOCUS_STOP)) busy = 0;
        return 0;
    }
};

static std::unique_ptr<F> make(Isp& i) { return F::create(F::Ioctl(std::ref(i))); }
static F::Request req(uint8_t mode, uint8_t trigger = ANDROID_CONTROL_AF_TRIGGER_IDLE) {
    F::Request r;
    r.mode = mode;
    r.trigger = trigger;
    r.arrayWidth = 4208; r.arrayHeight = 3120; r.frameWidth = 1280; r.frameHeight = 720;
    return r;
}
static F::Request manual(float d) {
    F::Request r = req(ANDROID_CONTROL_AF_MODE_OFF);
    r.hasDistance = true;
    r.distance = d;
    return r;
}
static int run(Isp& i, F& f, int n) { for (; n; n--) i.frame(); return f.result().afState; }

constexpr auto START = ANDROID_CONTROL_AF_TRIGGER_START;
constexpr auto CANCEL = ANDROID_CONTROL_AF_TRIGGER_CANCEL;
constexpr auto AUTO = ANDROID_CONTROL_AF_MODE_AUTO;
constexpr auto PICTURE = ANDROID_CONTROL_AF_MODE_CONTINUOUS_PICTURE;
constexpr auto VIDEO = ANDROID_CONTROL_AF_MODE_CONTINUOUS_VIDEO;
#define ST(x) ANDROID_CONTROL_AF_STATE_##x

static void which_cameras() {
    Isp a; CHECK(make(a) && make(a)->hasAuto() && make(a)->hasWindow());
    Isp b; b.driver = "uvcvideo"; CHECK(!make(b));
    Isp c; c.lens = false; CHECK(!make(c));
    Isp d; d.block = false; CHECK(make(d) && !make(d)->hasAuto());
}

static void positions() {
    for (int max : {511, 4095, 1023, 1}) {
        Isp i; i.max = max; auto f = make(i);
        for (int p = 0; p <= max; p++) CHECK(f->toPosition(f->toDistance(p)) == p);
        CHECK(f->toDistance(0) == 0.0f && f->toDistance(max) == F::kMinFocusDistance);
        CHECK(f->toPosition(-3.0f) == 0 && f->toPosition(99.0f) == max && f->toPosition(NAN) == 0);
    }
}

static void manual_mode() {
    for (bool block : {true, false}) {
        Isp i; i.block = block; auto f = make(i);
        f->request(req(PICTURE));
        i.scan();
        f->request(manual(2.5f));
        CHECK(i.pos == 1024 && (!block || !i.autoOn) && !i.busy);
        F::Result r = f->result();
        CHECK(r.distance == 2.5f && r.afState == ST(INACTIVE) && r.lensState == ANDROID_LENS_STATE_STATIONARY);
        int w = i.writes;
        for (int k = 0; k < 5; k++) f->request(manual(2.5f));
        CHECK(i.writes == w);                       // only changes go to the driver
        i.pos = 3000;                               // moved in the ISP panel: kept, and reported
        f->request(manual(2.5f));
        CHECK(i.pos == 3000 && f->result().distance == f->toDistance(3000));
        f->request(manual(10.0f));
        CHECK(i.pos == 4095);
        F::Request t = manual(10.0f); t.trigger = START; f->request(t);
        CHECK(f->result().afState == ST(INACTIVE) && (i.scans == 1));
    }
}

static void auto_mode() {
    Isp i; auto f = make(i);
    f->request(req(AUTO));
    CHECK(!i.autoOn && i.pos == 700 && f->result().afState == ST(INACTIVE) && !i.scans);
    int s = i.scans;
    i.sceneChange(); CHECK(i.scans == s);
    f->request(req(AUTO, START));
    CHECK(i.scans == s + 1 && f->result().afState == ST(ACTIVE_SCAN) && f->result().lensState == ANDROID_LENS_STATE_MOVING);
    f->request(req(AUTO, START)); CHECK(i.scans == s + 1);      // one at a time
    CHECK(run(i, *f, 5) == ST(FOCUSED_LOCKED) && f->result().distance > 5.0f);
    CHECK(run(i, *f, 5) == ST(FOCUSED_LOCKED));
    f->request(req(AUTO, CANCEL)); CHECK(f->result().afState == ST(INACTIVE));
    f->request(req(AUTO, START)); f->request(req(AUTO, CANCEL));
    CHECK(!i.busy && f->result().afState == ST(INACTIVE));
    i.flat = true;
    f->request(req(AUTO, START)); CHECK(run(i, *f, 5) == ST(NOT_FOCUSED_LOCKED));
    i.streaming = false;                                         // refused
    f->request(req(AUTO, START)); CHECK(f->result().afState == ST(NOT_FOCUSED_LOCKED));
    i.streaming = true; i.flat = false;
    f->request(req(AUTO, START)); i.busy = 0; i.reached = i.failed = false;  // stream restart drops the scan
    CHECK(f->result().afState == ST(NOT_FOCUSED_LOCKED));
    Isp n; n.block = false; auto g = make(n);                    // no AF block: as before
    g->request(req(AUTO, START)); CHECK(g->result().afState == ST(FOCUSED_LOCKED) && !n.scans);
    g->request(req(AUTO, CANCEL)); CHECK(g->result().afState == ST(INACTIVE));
}

static void continuous_mode(uint8_t mode) {
    Isp i; auto f = make(i);
    i.scan();                                                    // stream start
    f->request(req(mode));
    int s = i.scans;
    CHECK(f->result().afState == ST(PASSIVE_SCAN) && run(i, *f, 9) == ST(PASSIVE_FOCUSED));
    i.sceneChange(); CHECK(i.scans == s + 1 && f->result().afState == ST(PASSIVE_SCAN));
    run(i, *f, 5);
    f->request(req(mode, START));                                // photo: the lens stays
    CHECK(f->result().afState == ST(FOCUSED_LOCKED) && i.lock);
    i.sceneChange(); CHECK(i.scans == s + 1);
    f->request(req(mode, CANCEL));
    CHECK(!i.lock && i.scans == s + 1 && f->result().afState == ST(PASSIVE_FOCUSED));   // and no new scan after it
    i.sceneChange();
    f->request(req(mode, START));                                // during a scan
    if (mode == PICTURE) {
        CHECK(f->result().afState == ST(PASSIVE_SCAN) && run(i, *f, 5) == ST(FOCUSED_LOCKED));
        f->request(req(mode, CANCEL)); CHECK(i.scans == s + 2 && !i.lock);
    } else {
        CHECK(f->result().afState == ST(NOT_FOCUSED_LOCKED) && !i.busy);
        f->request(req(mode, CANCEL)); CHECK(i.scans == s + 3 && !i.lock && f->result().afState == ST(PASSIVE_SCAN));
        run(i, *f, 5);
    }
    i.flat = true; i.sceneChange(); CHECK(run(i, *f, 5) == ST(PASSIVE_UNFOCUSED));
    f->request(req(mode, START)); CHECK(f->result().afState == ST(NOT_FOCUSED_LOCKED));
    f->request(req(AUTO)); CHECK(!i.lock && !i.autoOn && f->result().afState == ST(INACTIVE));
    f->request(req(mode)); CHECK(i.autoOn && f->result().afState == ST(PASSIVE_SCAN));
}
static void continuous_picture() { continuous_mode(PICTURE); }
static void continuous_video() { continuous_mode(VIDEO); }

static void regions() {
    Isp i; auto f = make(i);
    auto at = [&](std::vector<int32_t> g, int fw, int fh, uint8_t trig = 0) {
        F::Request r = req(AUTO, trig);
        std::copy(g.begin(), g.end(), r.region);
        r.frameWidth = fw; r.frameHeight = fh;
        f->request(r);
    };
    auto win = [&](int s, int x, int y) { return i.win[0] == s && i.win[1] == x && i.win[2] == y; };
    at({0, 0, 0, 0, 0}, 1280, 720); CHECK(win(50, 50, 50));
    at({2054, 1510, 2154, 1610, 1000}, 1280, 720); CHECK(win(20, 50, 50));
    // 16:9 frame: 4208 x 2367 in the middle of the array, from line 376.5
    at({0, 376, 100, 476, 1000}, 1280, 720, START); CHECK(win(20, 1, 2) && i.busy);
    at({0, 0, 100, 100, 1000}, 1280, 720); CHECK(win(20, 1, 0));             // outside the frame: its edge
    at({0, 0, 4208, 3120, 1000}, 4208, 3120); CHECK(win(100, 50, 50));
    at({1052, 780, 3156, 2340, 1}, 4208, 3120); CHECK(win(50, 50, 50));
    at({4100, 3000, 4208, 3120, 1000}, 4208, 3120); CHECK(win(20, 99, 98));
    at({10, 10, 5, 5, 1000}, 1280, 720); CHECK(win(50, 50, 50));
    at({0, 376, 100, 476, 0}, 1280, 720); CHECK(win(50, 50, 50));
    int w = i.writes; at({0, 0, 0, 0, 0}, 1280, 720); CHECK(i.writes == w);
}

int main() {
    const std::pair<const char*, void (*)()> tests[] = {
            {"which_cameras", which_cameras}, {"positions", positions}, {"manual_mode", manual_mode},
            {"auto_mode", auto_mode}, {"continuous_picture", continuous_picture},
            {"continuous_video", continuous_video}, {"regions", regions}};
    for (const auto& [name, t] : tests) {
        int before = gFails;
        t();
        printf("%-20s %s\n", name, gFails == before ? "PASS" : "FAIL");
    }
    return gFails != 0;
}
