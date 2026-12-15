/*
 * Codec2 AIDL service for V4L2 stateful codecs (AMD ZynqMP VCU encoder, allegro-dvt driver) and the VCU decoder
 * (c2.vcu.avc.decoder / c2.vcu.hevc.decoder on AMD's vcu-ctrl-sw, vcu_dec/).
 *
 * external/v4l2_codec2 only ships a HIDL service (android.hardware.media.c2@1.2), which the framework compatibility
 * matrix of VINTF target level 202604 no longer lists (Codec2 is AIDL only there). Its components implement a plain
 * C2ComponentStore (V4L2ComponentStore), so this is AOSP's AIDL sample service
 * (frameworks/av/media/codec2/hal/services/vendor.cpp) with that store.
 *
 * Copyright 2019 The Android Open Source Project (sample service), Apache-2.0.
 */

#define LOG_TAG "android.hardware.media.c2-service-v4l2"

#include <android-base/logging.h>
#include <android/binder_manager.h>
#include <android/binder_process.h>
#include <codec2/aidl/ComponentStore.h>
#include <minijail.h>
#include <v4l2_codec2/v4l2/V4L2ComponentStore.h>

#include "C2VcuDecStore.h"

// default + device extension (V4L2 ioctls, epoll, eventfd): /vendor/etc/seccomp_policy
static constexpr char kBaseSeccompPolicyPath[] =
        "/vendor/etc/seccomp_policy/android.hardware.media.c2-default-seccomp_policy";
static constexpr char kExtSeccompPolicyPath[] =
        "/vendor/etc/seccomp_policy/android.hardware.media.c2-v4l2-extended-seccomp_policy";

// Extra threads may be needed to handle a stacked IPC sequence that contains alternating binder
// and hwbinder calls (see b/35283480), as in the sample.
static constexpr int kThreadCount = 8;

int main(int /* argc */, char** /* argv */) {
    using namespace ::aidl::android::hardware::media::c2;

    android::base::InitLogging(nullptr, android::base::LogdLogger());
    LOG(DEBUG) << "Service starting...";

    signal(SIGPIPE, SIG_IGN);
    android::SetUpMinijail(kBaseSeccompPolicyPath, kExtSeccompPolicyPath);

    ABinderProcess_setThreadPoolMaxThreadCount(kThreadCount);
    ABinderProcess_startThreadPool();

    std::shared_ptr<C2ComponentStore> v4l2Store = android::V4L2ComponentStore::Create();
    if (!v4l2Store) {
        LOG(ERROR) << "Cannot create the V4L2 C2ComponentStore.";
        return 1;
    }
    // + the VCU decoder components (vcu_dec/C2VcuDec.cpp, AMD vcu-ctrl-sw), the rest still goes to the V4L2 store
    //std::shared_ptr<IComponentStore> store =
    //        ::ndk::SharedRefBase::make<utils::ComponentStore>(v4l2Store);   (Off 2026-12-15: + VCU decoder)
    std::shared_ptr<IComponentStore> store =
            ::ndk::SharedRefBase::make<utils::ComponentStore>(android::CreateVcuDecComponentStore(v4l2Store));
    const std::string instance = std::string(IComponentStore::descriptor) + "/default";
    binder_exception_t ex = AServiceManager_addService(store->asBinder().get(), instance.c_str());
    if (ex != EX_NONE) {
        LOG(ERROR) << "Cannot register " << instance << " (exception " << ex << ").";
        return 1;
    }
    LOG(INFO) << "Codec2 V4L2 IComponentStore registered as " << instance;

    ABinderProcess_joinThreadPool();
    LOG(DEBUG) << "Service shutdown.";
    return 0;
}
