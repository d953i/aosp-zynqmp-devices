/*
 * ZynqMP VCU H.264/HEVC decoder as Codec2 components: c2.vcu.avc.decoder, c2.vcu.hevc.decoder.
 *
 * The VCU decoder has no V4L2 driver: AMD's al5d driver (kernel/files/drivers/media/platform/vcu-al5d) gives
 * /dev/allegroDecodeIP, and AMD's vcu-ctrl-sw (vendor/amd/external/vcu-ctrl-sw, liballegro_decode) drives its MCU.
 * This is a SimpleC2Component (as AOSP's c2.android.* software decoders) on that library:
 *
 * - Input: "unsplit" mode. Each input buffer is copied into a malloc'ed AL_TBuffer and pushed; the library copies it
 *   into its circular stream buffer and finds the access units itself (start codes). An access unit is decoded once
 *   the next one has arrived, so output trails input by one access unit (and by the DPB reordering).
 * - Work <-> frame: the library tells which frame buffer an access unit was decoded into (endDecoding, decode order).
 *   The frame indices of the input buffers that carry VCL NAL units are queued in decode order and matched to those
 *   callbacks; the display callback (display order) then finishes that work.
 * - Output, zero-copy: the decoder writes NV12 into the blocks of the client's pool (gralloc with the video decoder usage:
 *   contiguous memory, the VCU has no IOMMU), imported as dma-bufs. A feeder thread fetches free blocks and puts them
 *   into the library's frame pool; a displayed frame goes to the client as it is, and comes back as a free block when the
 *   client is done. The client may read a frame the decoder still uses as a reference: the library does not write a frame
 *   it gets back before the last reference is gone.
 * - Output, copy (fallback when the pool's blocks do not have the layout the VCU needs): the decoder's own DMA buffers,
 *   each displayed frame copied by the CPU. 1080p: ~25 frames/s, against the VCU's 175.
 * - Output is finished from the library's callback thread with SimpleC2Component::finish(). A frame of the work that
 *   process() is still handling (only possible while draining at end of stream) is kept and filled into that work.
 * - 8-bit 4:2:0 only (H.264 up to High, HEVC Main / Main Still Picture); a mid-stream resolution change beyond the
 *   allocated frame size is not supported yet.
 *
 * Interface parameters as frameworks/av/media/codec2/components/avc/C2SoftAvcDec.cpp.
 *
 * Copyright 2017 The Android Open Source Project (interface parameters), 2026 this device configuration.
 * SPDX-License-Identifier: Apache-2.0
 */

//#define LOG_NDEBUG 0
#define LOG_TAG "C2VcuDec"

#include "C2VcuDecStore.h"

#include <fcntl.h>
#include <pthread.h>
#include <sys/stat.h>
#include <unistd.h>

#include <atomic>
#include <chrono>
#include <cinttypes>
#include <condition_variable>
#include <cstring>
#include <deque>
#include <map>
#include <mutex>
#include <set>
#include <thread>
#include <vector>

#include <C2Config.h>
#include <C2Debug.h>
#include <C2PlatformSupport.h>
#include <SimpleC2Component.h>
#include <SimpleC2Interface.h>
#include <log/log.h>
#include <media/stagefright/foundation/MediaDefs.h>
#include <system/graphics.h>

extern "C" {
#include "lib_common/Allocator.h"
#include "lib_common/BufCommon.h"
#include "lib_common/BufferAPI.h"
#include "lib_common/BufferPictureDecMeta.h"
#include "lib_common/DisplayInfoMeta.h"
#include "lib_common/Error.h"
#include "lib_common/FourCC.h"
#include "lib_common/PicFormat.h"
#include "lib_common/PixMapBuffer.h"
#include "lib_common/Planes.h"
#include "lib_common_dec/DecBuffers.h"
#include "lib_common_dec/DecLinuxDriverCommunication.h"
#include "lib_common_dec/DecOutputSettings.h"
#include "lib_decode/DecSchedulerMcu.h"
#include "lib_decode/lib_decode.h"
#include "lib_fpga/DmaAlloc.h"
#include "lib_fpga/DmaAllocLinux.h"
}

namespace android {

namespace {

constexpr char kDevice[] = "/dev/allegroDecodeIP";
constexpr char kAvcName[] = "c2.vcu.avc.decoder";
constexpr char kHevcName[] = "c2.vcu.hevc.decoder";
constexpr C2Component::rank_t kRank = 0x80;  // as the V4L2 components (lower = preferred, c2.android.* 0x200)
constexpr size_t kMinInputBufferSize = 2 * 1024 * 1024;
constexpr uint32_t kDefaultOutputDelay = 8;
constexpr uint32_t kMaxOutputDelay = 34;
// decoder frame buffers beyond what the library asks for: the one being copied out, and one in flight
constexpr int32_t kExtraFrames = 2;
constexpr auto kDrainTimeout = std::chrono::seconds(5);
constexpr auto kFetchTimeout = std::chrono::seconds(2);
constexpr auto kResolutionTimeout = std::chrono::seconds(2);
// zero-copy: imported blocks kept for reuse (a surface has a fixed set; other pools may allocate new ones)
constexpr size_t kMaxSlots = 64;
constexpr uint64_t kUsageVideoDecoder = 1ull << 22;  // AIDL BufferUsage::VIDEO_DECODER: contiguous memory (minigbm)

int32_t roundUp(int32_t v, int32_t a) {
    return (v + a - 1) / a * a;
}

std::once_flag gLibInitOnce;
bool gLibInitOk = false;

}  // namespace

class C2VcuDec : public SimpleC2Component {
public:
    class IntfImpl;

    C2VcuDec(const char* name, c2_node_id_t id, AL_ECodec codec, const std::shared_ptr<IntfImpl>& intfImpl);
    ~C2VcuDec() override;

protected:
    c2_status_t onInit() override;
    c2_status_t onStop() override;
    void onReset() override;
    void onRelease() override;
    c2_status_t onFlush_sm() override;
    void process(const std::unique_ptr<C2Work>& work, const std::shared_ptr<C2BlockPool>& pool) override;
    c2_status_t drain(uint32_t drainMode, const std::shared_ptr<C2BlockPool>& pool) override;

private:
    struct Deferred {
        AL_TBuffer* frame;
        AL_TInfoDecode info;
        uint64_t index;
    };

    bool openDevice();
    void closeDevice();
    bool createDecoder();
    void destroyDecoder();
    bool pushInput(const uint8_t* data, size_t size);
    bool hasVcl(const uint8_t* data, size_t size) const;
    // sends |frame| to the client (its own block, or a copy); fills |work| (process thread) or finishes |index| (any thread)
    void deliverFrame(AL_TBuffer* frame, const AL_TInfoDecode& info, uint64_t index,
                      const std::unique_ptr<C2Work>* work);
    void finishEmpty(uint64_t index);
    c2_status_t drainInternal(uint32_t drainMode, const std::unique_ptr<C2Work>* work);
    void signalError(const char* what);

    // zero-copy output
    struct Slot {
        AL_TBuffer* frame = nullptr;             // the block's dma-buf as a decoder frame buffer
        std::shared_ptr<C2GraphicBlock> block;   // set while the decoder has it
        uint64_t used = 0;                       // for the oldest one
    };
    bool startZeroCopy();
    void stopFeeder();
    void feed();
    c2_status_t fetchBlock(std::shared_ptr<C2GraphicBlock>* block);
    bool giveBlock(const std::shared_ptr<C2GraphicBlock>& block);
    AL_TBuffer* importBlock(const std::shared_ptr<C2GraphicBlock>& block, int blockFd);
    std::shared_ptr<C2GraphicBlock> takeBlock(AL_TBuffer* frame);
    bool allocateFrames();
    static void cbImportFreed(AL_TBuffer* frame) {  // last reference (ours or the library's) gone
        const int fd = static_cast<int>(reinterpret_cast<intptr_t>(AL_Buffer_GetUserData(frame)));
        AL_Buffer_Destroy(frame);
        close(fd);
    }

    // vcu-ctrl-sw callbacks (its threads)
    static void cbEndParsing(AL_TBuffer*, void*, int32_t) {}
    static void cbEndDecoding(AL_TBuffer* frame, void* user) {
        static_cast<C2VcuDec*>(user)->onEndDecoding(frame);
    }
    static void cbDisplay(AL_TBuffer* frame, AL_TInfoDecode* info, void* user) {
        static_cast<C2VcuDec*>(user)->onDisplay(frame, info);
    }
    static AL_ERR cbResolutionFound(int32_t num, AL_TStreamSettings const* settings, AL_TCropInfo const* crop,
                                    void* user) {
        return static_cast<C2VcuDec*>(user)->onResolutionFound(num, settings, crop);
    }
    static void cbError(AL_ERR err, void* user) { static_cast<C2VcuDec*>(user)->onError(err); }
    static void cbFrameFreed(AL_TBuffer*) {}  // our frame buffers live until destroyDecoder()

    void onEndDecoding(AL_TBuffer* frame);
    void onDisplay(AL_TBuffer* frame, AL_TInfoDecode* info);
    AL_ERR onResolutionFound(int32_t num, AL_TStreamSettings const* settings, AL_TCropInfo const* crop);
    void onError(AL_ERR err);

    const std::shared_ptr<IntfImpl> mIntf;
    const AL_ECodec mCodec;

    AL_ICommunication* mComm = nullptr;
    AL_IDecScheduler* mScheduler = nullptr;
    AL_TAllocator* mAllocator = nullptr;
    AL_HDecoder mDec = nullptr;
    std::vector<AL_TBuffer*> mFrames;  // written by onResolutionFound, freed by destroyDecoder
    AL_TDimension mAllocDim = {0, 0};  // frame buffers: size, row length, format, number; set by onResolutionFound
    int32_t mPitch = 0;
    TFourCC mFourCC = 0;
    AL_TPicFormat mPicFormat;
    int32_t mNumFrames = 0;
    std::atomic<bool> mZeroCopy{false};
    std::shared_ptr<C2BlockPool> mBlockPool;  // the client's pool without SimpleC2Component's busy loop around it
    std::thread mFeeder;
    std::atomic<bool> mSignalledError{false};

    std::mutex mLock;  // guards everything below
    std::condition_variable mCond;
    std::shared_ptr<C2BlockPool> mPool;
    std::deque<uint64_t> mDecodeOrder;            // indices of pushed access units, not yet decoded
    std::map<AL_TBuffer*, uint64_t> mFrameIndex;  // decoded, not yet displayed
    std::set<uint64_t> mOutstanding;              // pushed access units without output yet
    std::vector<Deferred> mDeferred;              // frames of the work process() is handling
    bool mHaveCurrent = false;
    uint64_t mCurrentIndex = 0;
    bool mEos = false;
    bool mDropOutput = false;
    uint32_t mWidth = 0;
    uint32_t mHeight = 0;
    uint32_t mOutputDelay = kDefaultOutputDelay;
    bool mDelayChanged = false;
    bool mResolutionKnown = false;  // onResolutionFound() was called for this decoder
    uint32_t mNumVcl = 0;           // access units pushed into this decoder (process thread)
    bool mFeederStop = false;
    std::map<ino_t, Slot> mSlots;  // by dma-buf
    int32_t mHeld = 0;             // slots with a block: free or in use in the decoder
    uint64_t mUseCount = 0;
};

class C2VcuDec::IntfImpl : public SimpleInterface<void>::BaseParams {
public:
    IntfImpl(const std::shared_ptr<C2ReflectorHelper>& helper, const char* name, const char* mime, AL_ECodec codec)
        : SimpleInterface<void>::BaseParams(helper, name, C2Component::KIND_DECODER, C2Component::DOMAIN_VIDEO,
                                            mime) {
        noPrivateBuffers();
        noInputReferences();
        noOutputReferences();
        noInputLatency();
        noTimeStretch();

        addParameter(DefineParam(mActualOutputDelay, C2_PARAMKEY_OUTPUT_DELAY)
                             .withDefault(new C2PortActualDelayTuning::output(kDefaultOutputDelay))
                             .withFields({C2F(mActualOutputDelay, value).inRange(0, kMaxOutputDelay)})
                             .withSetter(Setter<decltype(*mActualOutputDelay)>::StrictValueWithNoDeps)
                             .build());

        addParameter(DefineParam(mAttrib, C2_PARAMKEY_COMPONENT_ATTRIBUTES)
                             .withConstValue(new C2ComponentAttributesSetting(C2Component::ATTRIB_IS_TEMPORAL))
                             .build());

        addParameter(DefineParam(mSize, C2_PARAMKEY_PICTURE_SIZE)
                             .withDefault(new C2StreamPictureSizeInfo::output(0u, 320, 240))
                             .withFields({
                                     C2F(mSize, width).inRange(2, 4096, 2),
                                     C2F(mSize, height).inRange(2, 4096, 2),
                             })
                             .withSetter(SizeSetter)
                             .build());

        addParameter(DefineParam(mMaxSize, C2_PARAMKEY_MAX_PICTURE_SIZE)
                             .withDefault(new C2StreamMaxPictureSizeTuning::output(0u, 320, 240))
                             .withFields({
                                     C2F(mSize, width).inRange(2, 4096, 2),
                                     C2F(mSize, height).inRange(2, 4096, 2),
                             })
                             .withSetter(MaxPictureSizeSetter, mSize)
                             .build());

        if (codec == AL_CODEC_AVC) {
            addParameter(
                    DefineParam(mProfileLevel, C2_PARAMKEY_PROFILE_LEVEL)
                            .withDefault(new C2StreamProfileLevelInfo::input(
                                    0u, C2Config::PROFILE_AVC_CONSTRAINED_BASELINE, C2Config::LEVEL_AVC_5_2))
                            .withFields({C2F(mProfileLevel, profile)
                                                 .oneOf({C2Config::PROFILE_AVC_CONSTRAINED_BASELINE,
                                                         C2Config::PROFILE_AVC_BASELINE,
                                                         C2Config::PROFILE_AVC_MAIN,
                                                         C2Config::PROFILE_AVC_CONSTRAINED_HIGH,
                                                         C2Config::PROFILE_AVC_PROGRESSIVE_HIGH,
                                                         C2Config::PROFILE_AVC_HIGH}),
                                         C2F(mProfileLevel, level)
                                                 .oneOf({C2Config::LEVEL_AVC_1, C2Config::LEVEL_AVC_1B,
                                                         C2Config::LEVEL_AVC_1_1, C2Config::LEVEL_AVC_1_2,
                                                         C2Config::LEVEL_AVC_1_3, C2Config::LEVEL_AVC_2,
                                                         C2Config::LEVEL_AVC_2_1, C2Config::LEVEL_AVC_2_2,
                                                         C2Config::LEVEL_AVC_3, C2Config::LEVEL_AVC_3_1,
                                                         C2Config::LEVEL_AVC_3_2, C2Config::LEVEL_AVC_4,
                                                         C2Config::LEVEL_AVC_4_1, C2Config::LEVEL_AVC_4_2,
                                                         C2Config::LEVEL_AVC_5, C2Config::LEVEL_AVC_5_1,
                                                         C2Config::LEVEL_AVC_5_2})})
                            .withSetter(ProfileLevelSetter, mSize)
                            .build());
        } else {
            addParameter(
                    DefineParam(mProfileLevel, C2_PARAMKEY_PROFILE_LEVEL)
                            .withDefault(new C2StreamProfileLevelInfo::input(
                                    0u, C2Config::PROFILE_HEVC_MAIN, C2Config::LEVEL_HEVC_MAIN_5_1))
                            .withFields({C2F(mProfileLevel, profile)
                                                 .oneOf({C2Config::PROFILE_HEVC_MAIN,
                                                         C2Config::PROFILE_HEVC_MAIN_STILL}),
                                         C2F(mProfileLevel, level)
                                                 .oneOf({C2Config::LEVEL_HEVC_MAIN_1, C2Config::LEVEL_HEVC_MAIN_2,
                                                         C2Config::LEVEL_HEVC_MAIN_2_1,
                                                         C2Config::LEVEL_HEVC_MAIN_3,
                                                         C2Config::LEVEL_HEVC_MAIN_3_1,
                                                         C2Config::LEVEL_HEVC_MAIN_4,
                                                         C2Config::LEVEL_HEVC_MAIN_4_1,
                                                         C2Config::LEVEL_HEVC_MAIN_5,
                                                         C2Config::LEVEL_HEVC_MAIN_5_1,
                                                         C2Config::LEVEL_HEVC_HIGH_4,
                                                         C2Config::LEVEL_HEVC_HIGH_4_1,
                                                         C2Config::LEVEL_HEVC_HIGH_5,
                                                         C2Config::LEVEL_HEVC_HIGH_5_1})})
                            .withSetter(ProfileLevelSetter, mSize)
                            .build());
        }

        addParameter(DefineParam(mMaxInputSize, C2_PARAMKEY_INPUT_MAX_BUFFER_SIZE)
                             .withDefault(new C2StreamMaxBufferSizeInfo::input(0u, kMinInputBufferSize))
                             .withFields({C2F(mMaxInputSize, value).any()})
                             .calculatedAs(MaxInputSizeSetter, mMaxSize)
                             .build());

        std::shared_ptr<C2StreamColorInfo::output> defaultColorInfo = C2StreamColorInfo::output::AllocShared(
                {C2ChromaOffsetStruct::ITU_YUV_420_0()}, 0u, 8u /* bitDepth */, C2Color::YUV_420);
        helper->addStructDescriptors<C2ChromaOffsetStruct>();
        addParameter(DefineParam(mColorInfo, C2_PARAMKEY_CODED_COLOR_INFO).withConstValue(defaultColorInfo).build());

        addParameter(DefineParam(mDefaultColorAspects, C2_PARAMKEY_DEFAULT_COLOR_ASPECTS)
                             .withDefault(new C2StreamColorAspectsTuning::output(
                                     0u, C2Color::RANGE_UNSPECIFIED, C2Color::PRIMARIES_UNSPECIFIED,
                                     C2Color::TRANSFER_UNSPECIFIED, C2Color::MATRIX_UNSPECIFIED))
                             .withFields({C2F(mDefaultColorAspects, range)
                                                  .inRange(C2Color::RANGE_UNSPECIFIED, C2Color::RANGE_OTHER),
                                          C2F(mDefaultColorAspects, primaries)
                                                  .inRange(C2Color::PRIMARIES_UNSPECIFIED, C2Color::PRIMARIES_OTHER),
                                          C2F(mDefaultColorAspects, transfer)
                                                  .inRange(C2Color::TRANSFER_UNSPECIFIED, C2Color::TRANSFER_OTHER),
                                          C2F(mDefaultColorAspects, matrix)
                                                  .inRange(C2Color::MATRIX_UNSPECIFIED, C2Color::MATRIX_OTHER)})
                             .withSetter(DefaultColorAspectsSetter)
                             .build());

        addParameter(DefineParam(mCodedColorAspects, C2_PARAMKEY_VUI_COLOR_ASPECTS)
                             .withDefault(new C2StreamColorAspectsInfo::input(
                                     0u, C2Color::RANGE_LIMITED, C2Color::PRIMARIES_UNSPECIFIED,
                                     C2Color::TRANSFER_UNSPECIFIED, C2Color::MATRIX_UNSPECIFIED))
                             .withFields({C2F(mCodedColorAspects, range)
                                                  .inRange(C2Color::RANGE_UNSPECIFIED, C2Color::RANGE_OTHER),
                                          C2F(mCodedColorAspects, primaries)
                                                  .inRange(C2Color::PRIMARIES_UNSPECIFIED, C2Color::PRIMARIES_OTHER),
                                          C2F(mCodedColorAspects, transfer)
                                                  .inRange(C2Color::TRANSFER_UNSPECIFIED, C2Color::TRANSFER_OTHER),
                                          C2F(mCodedColorAspects, matrix)
                                                  .inRange(C2Color::MATRIX_UNSPECIFIED, C2Color::MATRIX_OTHER)})
                             .withSetter(CodedColorAspectsSetter)
                             .build());

        addParameter(DefineParam(mColorAspects, C2_PARAMKEY_COLOR_ASPECTS)
                             .withDefault(new C2StreamColorAspectsInfo::output(
                                     0u, C2Color::RANGE_UNSPECIFIED, C2Color::PRIMARIES_UNSPECIFIED,
                                     C2Color::TRANSFER_UNSPECIFIED, C2Color::MATRIX_UNSPECIFIED))
                             .withFields({C2F(mColorAspects, range)
                                                  .inRange(C2Color::RANGE_UNSPECIFIED, C2Color::RANGE_OTHER),
                                          C2F(mColorAspects, primaries)
                                                  .inRange(C2Color::PRIMARIES_UNSPECIFIED, C2Color::PRIMARIES_OTHER),
                                          C2F(mColorAspects, transfer)
                                                  .inRange(C2Color::TRANSFER_UNSPECIFIED, C2Color::TRANSFER_OTHER),
                                          C2F(mColorAspects, matrix)
                                                  .inRange(C2Color::MATRIX_UNSPECIFIED, C2Color::MATRIX_OTHER)})
                             .withSetter(ColorAspectsSetter, mDefaultColorAspects, mCodedColorAspects)
                             .build());

        addParameter(DefineParam(mPixelFormat, C2_PARAMKEY_PIXEL_FORMAT)
                             .withConstValue(new C2StreamPixelFormatInfo::output(0u, HAL_PIXEL_FORMAT_YCBCR_420_888))
                             .build());
    }

    static C2R SizeSetter(bool mayBlock, const C2P<C2StreamPictureSizeInfo::output>& oldMe,
                          C2P<C2StreamPictureSizeInfo::output>& me) {
        (void)mayBlock;
        C2R res = C2R::Ok();
        if (!me.F(me.v.width).supportsAtAll(me.v.width)) {
            res = res.plus(C2SettingResultBuilder::BadValue(me.F(me.v.width)));
            me.set().width = oldMe.v.width;
        }
        if (!me.F(me.v.height).supportsAtAll(me.v.height)) {
            res = res.plus(C2SettingResultBuilder::BadValue(me.F(me.v.height)));
            me.set().height = oldMe.v.height;
        }
        return res;
    }

    static C2R MaxPictureSizeSetter(bool mayBlock, C2P<C2StreamMaxPictureSizeTuning::output>& me,
                                    const C2P<C2StreamPictureSizeInfo::output>& size) {
        (void)mayBlock;
        me.set().width = c2_min(c2_max(me.v.width, size.v.width), 4096u);
        me.set().height = c2_min(c2_max(me.v.height, size.v.height), 4096u);
        return C2R::Ok();
    }

    static C2R MaxInputSizeSetter(bool mayBlock, C2P<C2StreamMaxBufferSizeInfo::input>& me,
                                  const C2P<C2StreamMaxPictureSizeTuning::output>& maxSize) {
        (void)mayBlock;
        // assume compression ratio of 2
        me.set().value =
                c2_max((((maxSize.v.width + 15) / 16) * ((maxSize.v.height + 15) / 16) * 192), kMinInputBufferSize);
        return C2R::Ok();
    }

    static C2R ProfileLevelSetter(bool mayBlock, C2P<C2StreamProfileLevelInfo::input>& me,
                                  const C2P<C2StreamPictureSizeInfo::output>& size) {
        (void)mayBlock;
        (void)size;
        (void)me;
        return C2R::Ok();
    }

    static C2R DefaultColorAspectsSetter(bool mayBlock, C2P<C2StreamColorAspectsTuning::output>& me) {
        (void)mayBlock;
        if (me.v.range > C2Color::RANGE_OTHER) me.set().range = C2Color::RANGE_OTHER;
        if (me.v.primaries > C2Color::PRIMARIES_OTHER) me.set().primaries = C2Color::PRIMARIES_OTHER;
        if (me.v.transfer > C2Color::TRANSFER_OTHER) me.set().transfer = C2Color::TRANSFER_OTHER;
        if (me.v.matrix > C2Color::MATRIX_OTHER) me.set().matrix = C2Color::MATRIX_OTHER;
        return C2R::Ok();
    }

    static C2R CodedColorAspectsSetter(bool mayBlock, C2P<C2StreamColorAspectsInfo::input>& me) {
        (void)mayBlock;
        if (me.v.range > C2Color::RANGE_OTHER) me.set().range = C2Color::RANGE_OTHER;
        if (me.v.primaries > C2Color::PRIMARIES_OTHER) me.set().primaries = C2Color::PRIMARIES_OTHER;
        if (me.v.transfer > C2Color::TRANSFER_OTHER) me.set().transfer = C2Color::TRANSFER_OTHER;
        if (me.v.matrix > C2Color::MATRIX_OTHER) me.set().matrix = C2Color::MATRIX_OTHER;
        return C2R::Ok();
    }

    static C2R ColorAspectsSetter(bool mayBlock, C2P<C2StreamColorAspectsInfo::output>& me,
                                  const C2P<C2StreamColorAspectsTuning::output>& def,
                                  const C2P<C2StreamColorAspectsInfo::input>& coded) {
        (void)mayBlock;
        // default values for all unspecified fields, coded values for specified ones
        me.set().range = coded.v.range == C2Color::RANGE_UNSPECIFIED ? def.v.range : coded.v.range;
        me.set().primaries =
                coded.v.primaries == C2Color::PRIMARIES_UNSPECIFIED ? def.v.primaries : coded.v.primaries;
        me.set().transfer = coded.v.transfer == C2Color::TRANSFER_UNSPECIFIED ? def.v.transfer : coded.v.transfer;
        me.set().matrix = coded.v.matrix == C2Color::MATRIX_UNSPECIFIED ? def.v.matrix : coded.v.matrix;
        return C2R::Ok();
    }

    std::shared_ptr<C2StreamColorAspectsInfo::output> getColorAspects_l() { return mColorAspects; }

private:
    std::shared_ptr<C2StreamProfileLevelInfo::input> mProfileLevel;
    std::shared_ptr<C2StreamPictureSizeInfo::output> mSize;
    std::shared_ptr<C2StreamMaxPictureSizeTuning::output> mMaxSize;
    std::shared_ptr<C2StreamMaxBufferSizeInfo::input> mMaxInputSize;
    std::shared_ptr<C2StreamColorInfo::output> mColorInfo;
    std::shared_ptr<C2StreamColorAspectsInfo::input> mCodedColorAspects;
    std::shared_ptr<C2StreamColorAspectsTuning::output> mDefaultColorAspects;
    std::shared_ptr<C2StreamColorAspectsInfo::output> mColorAspects;
    std::shared_ptr<C2StreamPixelFormatInfo::output> mPixelFormat;
};

C2VcuDec::C2VcuDec(const char* name, c2_node_id_t id, AL_ECodec codec, const std::shared_ptr<IntfImpl>& intfImpl)
    : SimpleC2Component(std::make_shared<SimpleInterface<IntfImpl>>(name, id, intfImpl)),
      mIntf(intfImpl),
      mCodec(codec) {
    ALOGV("%s", name);
}

C2VcuDec::~C2VcuDec() {
    onRelease();
}

c2_status_t C2VcuDec::onInit() {
    return openDevice() ? C2_OK : C2_CORRUPTED;
}

c2_status_t C2VcuDec::onStop() {
    destroyDecoder();
    mSignalledError = false;
    return C2_OK;
}

void C2VcuDec::onReset() {
    (void)onStop();
}

void C2VcuDec::onRelease() {
    destroyDecoder();
    closeDevice();
}

c2_status_t C2VcuDec::onFlush_sm() {
    destroyDecoder();  // the next input starts a new decoder channel
    mSignalledError = false;
    return C2_OK;
}

bool C2VcuDec::openDevice() {
    if (mScheduler) return true;
    std::call_once(gLibInitOnce, [] {
        gLibInitOk = !AL_IS_ERROR_CODE(AL_Lib_Decoder_Init(AL_LIB_DECODER_ARCH_HOST));
    });
    if (!gLibInitOk) {
        ALOGE("AL_Lib_Decoder_Init failed");
        return false;
    }
    mComm = AL_CreateDecLinuxDriverCommunication(kDevice);
    if (!mComm) {
        ALOGE("cannot open %s", kDevice);
        return false;
    }
    mScheduler = AL_DecSchedulerMcu_Create(mComm);
    mAllocator = AL_DmaAlloc_Create(kDevice);
    if (!mScheduler || !mAllocator) {
        ALOGE("cannot create the MCU scheduler / DMA allocator on %s", kDevice);
        closeDevice();
        return false;
    }
    return true;
}

void C2VcuDec::closeDevice() {
    if (mScheduler) AL_IDecScheduler_Destroy(mScheduler);
    mScheduler = nullptr;
    if (mComm) AL_ICommunication_Destroy(mComm);
    mComm = nullptr;
    if (mAllocator) AL_Allocator_Destroy(mAllocator);
    mAllocator = nullptr;
}

bool C2VcuDec::createDecoder() {
    if (!openDevice()) return false;

    AL_TDecSettings settings;
    AL_DecSettings_SetDefaults(&settings);
    settings.eCodec = mCodec;
    settings.eInputMode = AL_DEC_UNSPLIT_INPUT;
    settings.bUseIFramesAsSyncPoint = true;  // a stream may start at a non-IDR I frame (seek)
    if (AL_DecSettings_CheckValidity(&settings, nullptr) != 0 || AL_DecSettings_CheckCoherency(&settings, nullptr) < 0) {
        ALOGE("invalid decoder settings");
        return false;
    }

    AL_TDecCallBacks cb = {};
    cb.endParsingCB = {&cbEndParsing, this};
    cb.endDecodingCB = {&cbEndDecoding, this};
    cb.displayCB = {&cbDisplay, this};
    cb.resolutionFoundCB = {&cbResolutionFound, this};
    cb.parsedSeiCB = {nullptr, nullptr};
    cb.errorCB = {&cbError, this};

    AL_HDecoder dec = nullptr;
    AL_ERR err = AL_Decoder_Create(&dec, mScheduler, mAllocator, &settings, &cb);
    if (AL_IS_ERROR_CODE(err) || !dec) {
        ALOGE("AL_Decoder_Create: %s", AL_Codec_ErrorToString(err));
        return false;
    }
    mDec = dec;
    ALOGV("decoder channel created");
    return true;
}

void C2VcuDec::destroyDecoder() {
    {
        std::lock_guard<std::mutex> l(mLock);
        mDropOutput = true;  // callbacks while the channel goes away: no output, no buffer handed back
    }
    stopFeeder();
    if (mDec) {
        AL_Decoder_Destroy(mDec);
        mDec = nullptr;
    }
    stopFeeder();  // onResolutionFound() may have started it meanwhile
    std::vector<Deferred> deferred;
    std::map<ino_t, Slot> slots;
    {
        std::lock_guard<std::mutex> l(mLock);
        deferred.swap(mDeferred);
        slots.swap(mSlots);
        mHeld = 0;
        mDecodeOrder.clear();
        mFrameIndex.clear();
        mOutstanding.clear();
        mHaveCurrent = false;
        mEos = false;
        mDropOutput = false;
        mResolutionKnown = false;
        mNumVcl = 0;
        mPool.reset();
    }
    for (auto& d : deferred) AL_Buffer_Unref(d.frame);
    for (auto& s : slots) AL_Buffer_Unref(s.second.frame);
    for (AL_TBuffer* f : mFrames) AL_Buffer_Destroy(f);
    mFrames.clear();
    mAllocDim = {0, 0};
    mNumFrames = 0;
    mZeroCopy = false;
    mBlockPool.reset();
}

bool C2VcuDec::hasVcl(const uint8_t* p, size_t n) const {
    for (size_t i = 0; i + 3 < n; ++i) {
        if (p[i] != 0 || p[i + 1] != 0 || p[i + 2] != 1) continue;
        const uint8_t h = p[i + 3];
        if (mCodec == AL_CODEC_AVC) {
            const int type = h & 0x1f;
            if (type >= 1 && type <= 5) return true;  // coded slice (non-IDR, partitions, IDR)
        } else {
            const int type = (h >> 1) & 0x3f;
            if (type <= 31) return true;  // VCL NAL unit types 0..31
        }
        i += 3;
    }
    return false;
}

bool C2VcuDec::pushInput(const uint8_t* data, size_t size) {
    // unsplit input: the library copies it into its circular stream buffer and then frees it (AL_Buffer_Destroy)
    AL_TBuffer* buf = AL_Buffer_Create_And_Allocate(AL_GetDefaultAllocator(), size, &AL_Buffer_Destroy);
    if (!buf) return false;
    memcpy(AL_Buffer_GetData(buf), data, size);
    AL_Buffer_Ref(buf);
    const bool ok = AL_Decoder_PushStreamBuffer(mDec, buf, size, AL_STREAM_BUF_FLAG_UNKNOWN);
    AL_Buffer_Unref(buf);
    return ok;
}

void C2VcuDec::signalError(const char* what) {
    ALOGE("%s", what);
    mSignalledError = true;
    std::lock_guard<std::mutex> l(mLock);
    mCond.notify_all();
}

static void fillEmptyWork(const std::unique_ptr<C2Work>& work) {
    work->worklets.front()->output.flags = (C2FrameData::flags_t)0;
    work->worklets.front()->output.buffers.clear();
    work->worklets.front()->output.ordinal = work->input.ordinal;
    work->workletsProcessed = 1u;
}

void C2VcuDec::finishEmpty(uint64_t index) {
    finish(index, [](const std::unique_ptr<C2Work>& work) { fillEmptyWork(work); });
}

void C2VcuDec::process(const std::unique_ptr<C2Work>& work, const std::shared_ptr<C2BlockPool>& pool) {
    work->result = C2_OK;
    work->workletsProcessed = 0u;
    work->worklets.front()->output.flags = work->input.flags;
    const uint64_t index = work->input.ordinal.frameIndex.peeku();
    const bool eos = (work->input.flags & C2FrameData::FLAG_END_OF_STREAM) != 0;
    const bool codecConfig = (work->input.flags & C2FrameData::FLAG_CODEC_CONFIG) != 0;

    if (mSignalledError) {
        work->result = C2_CORRUPTED;
        work->workletsProcessed = 1u;
        return;
    }

    // frames kept back while the previous work was in process(): that work is pending now, finish them
    std::vector<Deferred> deferred;
    {
        std::lock_guard<std::mutex> l(mLock);
        mPool = pool;
        deferred.swap(mDeferred);
        mHaveCurrent = true;
        mCurrentIndex = index;
    }
    for (auto& d : deferred) {
        deliverFrame(d.frame, d.info, d.index, nullptr);
        if (mDec && !mZeroCopy) AL_Decoder_PutDisplayPicture(mDec, d.frame);
        AL_Buffer_Unref(d.frame);
    }

    if (!mDec && !createDecoder()) {
        mSignalledError = true;
        work->result = C2_CORRUPTED;
        work->workletsProcessed = 1u;
        return;
    }

    bool vcl = false;
    if (!work->input.buffers.empty()) {
        C2ReadView rView = work->input.buffers[0]->data().linearBlocks().front().map().get();
        const size_t inSize = rView.capacity();
        if (inSize && rView.error()) {
            ALOGE("read view map failed %d", rView.error());
            work->result = C2_CORRUPTED;
            work->workletsProcessed = 1u;
            return;
        }
        if (inSize > 0) {
            vcl = !codecConfig && hasVcl(rView.data(), inSize);
            if (vcl) {
                std::lock_guard<std::mutex> l(mLock);
                mDecodeOrder.push_back(index);
                mOutstanding.insert(index);
            }
            if (!pushInput(rView.data(), inSize)) {
                ALOGE("AL_Decoder_PushStreamBuffer failed (%zu bytes)", inSize);
                if (vcl) {
                    std::lock_guard<std::mutex> l(mLock);
                    if (!mDecodeOrder.empty() && mDecodeOrder.back() == index) mDecodeOrder.pop_back();
                    mOutstanding.erase(index);
                }
                mSignalledError = true;
                work->result = C2_CORRUPTED;
                work->workletsProcessed = 1u;
                return;
            }
        }
    }
    // codec config and non-VCL input: done now; an access unit stays pending until its frame is displayed
    if (!vcl) fillEmptyWork(work);

    // Tell the client the stream's output delay before the first picture: it queues no more than delay + 4 access units
    // without output, and a stream whose SPS does not limit the reordering gives its first picture only when the DPB is
    // full (H.264 720p with 20 frame buffers: 12 queued, decoder and client waited for each other, 2026-12-15). The
    // library knows the DPB size once the first access unit is complete, i.e. after the second or third one.
    if (vcl && !eos) {
        bool changed = false;
        uint32_t delay = 0;
        {
            std::unique_lock<std::mutex> l(mLock);
            if (++mNumVcl >= 3 && !mResolutionKnown) {
                mCond.wait_for(l, kResolutionTimeout, [this] { return mResolutionKnown || mSignalledError; });
            }
            changed = mDelayChanged;
            mDelayChanged = false;
            delay = mOutputDelay;
        }
        C2PortActualDelayTuning::output outputDelay(delay);
        std::vector<std::unique_ptr<C2SettingResult>> failures;
        if (changed && mIntf->config({&outputDelay}, C2_MAY_BLOCK, &failures) == C2_OK) {
            cloneAndSend(index, work, [&outputDelay](const std::unique_ptr<C2Work>& clone) {
                clone->worklets.front()->output.flags = C2FrameData::FLAG_INCOMPLETE;
                clone->worklets.front()->output.buffers.clear();
                clone->worklets.front()->output.ordinal = clone->input.ordinal;
                clone->worklets.front()->output.configUpdate.push_back(C2Param::Copy(outputDelay));
                clone->workletsProcessed = 1u;
            });
        }
    }

    if (eos) drainInternal(DRAIN_COMPONENT_WITH_EOS, &work);
}

c2_status_t C2VcuDec::drain(uint32_t drainMode, const std::shared_ptr<C2BlockPool>& pool) {
    {
        std::lock_guard<std::mutex> l(mLock);
        mPool = pool;
        mHaveCurrent = false;  // the last processed work is pending by now
    }
    return drainInternal(drainMode, nullptr);
}

c2_status_t C2VcuDec::drainInternal(uint32_t drainMode, const std::unique_ptr<C2Work>* work) {
    if (drainMode == NO_DRAIN) {
        ALOGW("drain with NO_DRAIN: no-op");
        return C2_OK;
    }
    if (drainMode == DRAIN_CHAIN) {
        ALOGW("DRAIN_CHAIN not supported");
        return C2_OMITTED;
    }
    const uint64_t current = work ? (*work)->input.ordinal.frameIndex.peeku() : 0;

    if (mDec) {
        {
            std::lock_guard<std::mutex> l(mLock);
            mEos = false;
        }
        AL_Decoder_Flush(mDec);  // decode what is left, display everything, then the end-of-stream callback
        std::unique_lock<std::mutex> l(mLock);
        if (!mCond.wait_for(l, kDrainTimeout, [this] { return mEos || mSignalledError; })) {
            ALOGE("drain: no end of stream from the decoder after %lld s",
                  (long long)std::chrono::duration_cast<std::chrono::seconds>(kDrainTimeout).count());
        }
    }

    std::vector<Deferred> deferred;
    std::set<uint64_t> leftover;
    {
        std::lock_guard<std::mutex> l(mLock);
        deferred.swap(mDeferred);
        leftover.swap(mOutstanding);
        mDecodeOrder.clear();
        mFrameIndex.clear();
    }
    for (auto& d : deferred) {
        leftover.erase(d.index);
        deliverFrame(d.frame, d.info, d.index, (work && d.index == current) ? work : nullptr);
        AL_Buffer_Unref(d.frame);
    }
    // access units that produced no picture (errors, frames not output): return their work empty
    for (uint64_t i : leftover) {
        if (work && i == current) continue;
        finishEmpty(i);
    }
    if (work) {
        if (!(*work)->workletsProcessed) fillEmptyWork(*work);
        if (drainMode == DRAIN_COMPONENT_WITH_EOS) {
            (*work)->worklets.front()->output.flags = C2FrameData::FLAG_END_OF_STREAM;
        }
    }
    // a flushed channel does not take more input: the next one creates a new decoder
    destroyDecoder();
    return mSignalledError ? C2_CORRUPTED : C2_OK;
}

void C2VcuDec::onEndDecoding(AL_TBuffer* frame) {
    std::lock_guard<std::mutex> l(mLock);
    if (mDecodeOrder.empty()) {
        ALOGW("decoded frame %p without a pending access unit", frame);
        return;
    }
    mFrameIndex[frame] = mDecodeOrder.front();
    mDecodeOrder.pop_front();
}

void C2VcuDec::onDisplay(AL_TBuffer* frame, AL_TInfoDecode* info) {
    if (!frame && !info) {  // end of stream after AL_Decoder_Flush()
        std::lock_guard<std::mutex> l(mLock);
        mEos = true;
        mCond.notify_all();
        return;
    }
    if (!frame) return;

    uint64_t index = 0;
    bool known = false;
    {
        std::lock_guard<std::mutex> l(mLock);
        if (mDropOutput) return;
        auto it = mFrameIndex.find(frame);
        if (it != mFrameIndex.end()) {
            index = it->second;
            known = true;
            mFrameIndex.erase(it);
        }
        if (!info) {
            // released without display: its work stays in mOutstanding and is returned empty at drain
            for (auto& s : mSlots) {
                if (s.second.frame == frame && s.second.block) {
                    s.second.block.reset();
                    --mHeld;
                    mCond.notify_all();
                }
            }
            return;
        }
        if (known) mOutstanding.erase(index);
        if (known && mHaveCurrent && index == mCurrentIndex) {
            // the work is still in process(): keep the frame, process()/drain fills it in
            AL_Buffer_Ref(frame);
            mDeferred.push_back({frame, *info, index});
            return;
        }
    }
    AL_Buffer_Ref(frame);
    if (known) {
        deliverFrame(frame, *info, index, nullptr);
    } else {
        ALOGW("displayed frame %p without a work", frame);
    }
    // zero-copy: the block went to the client, the feeder brings it back
    if ((!mZeroCopy || !known) && !AL_Decoder_PutDisplayPicture(mDec, frame)) {
        ALOGW("AL_Decoder_PutDisplayPicture failed");
    }
    AL_Buffer_Unref(frame);
}

AL_ERR C2VcuDec::onResolutionFound(int32_t num, AL_TStreamSettings const* settings, AL_TCropInfo const* crop) {
    (void)crop;
    if (settings->iBitDepth > 8 || settings->eChroma != AL_CHROMA_4_2_0) {
        ALOGE("unsupported stream: %d-bit, chroma mode %d (8-bit 4:2:0 only)", settings->iBitDepth,
              (int)settings->eChroma);
        signalError("unsupported stream format");
        return AL_ERR_REQUEST_MALFORMED;
    }

    AL_TDecOutputSettings out;
    SetDefaultDecOutputSettings(&out);
    out.tPicFormat.eChromaMode = AL_CHROMA_4_2_0;
    out.tPicFormat.uBitDepth = 8;
    out.tPicFormat.ePlaneMode = GetInternalBufPlaneMode(AL_CHROMA_4_2_0);  // semi-planar: NV12
    out.tPicFormat.eComponentOrder = AL_COMPONENT_ORDER_YUV;
    out.tPicFormat.eStorageMode = AL_FB_RASTER;
    out.tPicFormat.bCompressed = false;
    if (!AL_Decoder_ConfigureOutputSettings(mDec, &out)) {
        ALOGE("AL_Decoder_ConfigureOutputSettings failed");
        return AL_Decoder_GetLastError(mDec);
    }

    // as exe_decoder: buffers rounded up to 64 (the largest LCU) so that same-LCU resolution changes fit
    const AL_TDimension dim = {roundUp(settings->tDim.iWidth, 64), roundUp(settings->tDim.iHeight, 64)};
    if (mAllocDim.iWidth) {
        if (dim.iWidth <= mAllocDim.iWidth && dim.iHeight <= mAllocDim.iHeight && num + kExtraFrames <= mNumFrames) {
            std::lock_guard<std::mutex> l(mLock);
            mResolutionKnown = true;
            mCond.notify_all();
            return AL_SUCCESS;
        }
        ALOGE("resolution change to %dx%d beyond the allocated %dx%d: not supported", settings->tDim.iWidth,
              settings->tDim.iHeight, mAllocDim.iWidth, mAllocDim.iHeight);
        signalError("resolution change");
        return AL_ERR_NO_MEMORY;
    }

    mAllocDim = dim;
    mPicFormat = out.tPicFormat;
    mPitch = AL_Decoder_GetMinPitch(dim.iWidth, &mPicFormat);
    mFourCC = AL_GetFourCC(&mPicFormat);
    mNumFrames = num + kExtraFrames;
    {
        std::lock_guard<std::mutex> l(mLock);
        // the client's pool must have the decoder's frames and the ones on their way to the display
        const uint32_t delay = c2_min((uint32_t)mNumFrames + 1, kMaxOutputDelay);
        if (delay != mOutputDelay) {
            mOutputDelay = delay;
            mDelayChanged = true;
        }
        mResolutionKnown = true;
        mCond.notify_all();
    }
    if (!startZeroCopy() && !allocateFrames()) return AL_ERR_NO_MEMORY;
    ALOGI("%dx%d (%s), %d frame buffers %dx%d, pitch %d, %s", settings->tDim.iWidth, settings->tDim.iHeight,
          mCodec == AL_CODEC_AVC ? "H.264" : "HEVC", mNumFrames, dim.iWidth, dim.iHeight, mPitch,
          mZeroCopy ? "zero-copy" : "copied to the output by the CPU");
    return AL_SUCCESS;
}

// Fallback: the decoder's own frame buffers
bool C2VcuDec::allocateFrames() {
    AL_EPlaneId used[AL_MAX_BUFFER_PLANES];
    const int32_t numPlanes = AL_Plane_GetBufferPixelPlanes(mPicFormat, used);
    std::vector<AL_TPlaneDescription> planes;
    int32_t size = 0;
    for (int32_t i = 0; i < numPlanes; ++i) {
        const bool luma = used[i] == AL_PLANE_Y || used[i] == AL_PLANE_YUV;
        const int32_t p = luma ? mPitch : AL_GetChromaPitch(mFourCC, mPitch);
        planes.push_back({used[i], size, p});
        if (used[i] == AL_PLANE_U) planes.push_back({AL_PLANE_UV, size, p});
        size += AL_DecGetAllocSize_Frame_PixPlane(&mPicFormat, mAllocDim, p, used[i]);
    }
    for (int32_t i = 0; i < mNumFrames; ++i) {
        AL_TBuffer* buf = AL_PixMapBuffer_Create(mAllocator, &cbFrameFreed, mAllocDim, mFourCC);
        if (!buf) {
            signalError("AL_PixMapBuffer_Create failed");
            return false;
        }
        if (!AL_PixMapBuffer_Allocate_And_AddPlanes(buf, size, planes.data(), (int32_t)planes.size(), "c2vcu")) {
            AL_Buffer_Destroy(buf);
            ALOGE("frame buffer %d of %d (%d bytes): DMA allocation failed (CMA)", i, mNumFrames, size);
            signalError("frame buffer allocation");
            return false;
        }
        AL_Buffer_AddMetaData(buf, (AL_TMetaData*)AL_PictureDecMetaData_Create());
        AL_Buffer_AddMetaData(buf, (AL_TMetaData*)AL_DisplayInfoMetaData_Create());
        mFrames.push_back(buf);
        if (!AL_Decoder_PutDisplayPicture(mDec, buf)) {
            signalError("AL_Decoder_PutDisplayPicture failed");
            return false;
        }
    }
    return true;
}

// ---- zero-copy output

c2_status_t C2VcuDec::fetchBlock(std::shared_ptr<C2GraphicBlock>* block) {
    // as wide as the decoder's row length and as high as its frame buffers; the client gets the picture as a crop
    const C2MemoryUsage usage(C2MemoryUsage::CPU_READ, kUsageVideoDecoder);
    return mBlockPool->fetchGraphicBlock(mPitch, mAllocDim.iHeight, HAL_PIXEL_FORMAT_YCBCR_420_888, usage, block);
}

// Tries the first block of the client's pool; false: use allocateFrames()
bool C2VcuDec::startZeroCopy() {
    std::shared_ptr<C2BlockPool> pool;
    {
        std::lock_guard<std::mutex> l(mLock);
        if (mDropOutput) return false;  // decoder going away (maybe from the destructor: no shared_from_this)
        pool = mPool;
    }
    const std::shared_ptr<C2Component> self = weak_from_this().lock();
    if (!pool || !self || GetCodec2BlockPool(pool->getLocalId(), self, &mBlockPool) != C2_OK) {
        ALOGW("no direct access to the output pool");
        return false;
    }
    std::shared_ptr<C2GraphicBlock> block;
    const c2_status_t err = fetchBlock(&block);
    if (err != C2_OK) {
        ALOGW("first output block: %d", err);
        return false;
    }
    if (!giveBlock(block)) return false;
    mZeroCopy = true;
    std::lock_guard<std::mutex> l(mLock);
    if (!mDropOutput) {
        mFeederStop = false;
        mFeeder = std::thread(&C2VcuDec::feed, this);
    }
    return true;
}

void C2VcuDec::stopFeeder() {
    std::thread feeder;
    {
        std::lock_guard<std::mutex> l(mLock);
        mFeederStop = true;
        mCond.notify_all();
        feeder.swap(mFeeder);
    }
    if (feeder.joinable()) feeder.join();
}

// Thread: keeps mNumFrames blocks in the decoder
void C2VcuDec::feed() {
    pthread_setname_np(pthread_self(), "c2vcu-feeder");
    for (;;) {
        {
            std::unique_lock<std::mutex> l(mLock);
            mCond.wait(l, [this] { return mFeederStop || mHeld < mNumFrames; });
            if (mFeederStop) return;
        }
        std::shared_ptr<C2GraphicBlock> block;
        const c2_status_t err = fetchBlock(&block);
        if (err == C2_BLOCKING || err == C2_TIMED_OUT) {  // the client has them all
            std::unique_lock<std::mutex> l(mLock);
            if (mCond.wait_for(l, std::chrono::milliseconds(1), [this] { return mFeederStop; })) return;
            continue;
        }
        if (err != C2_OK) {
            ALOGW("output pool: %d", err);  // the surface is gone
            signalError("no output block");
            return;
        }
        if (!giveBlock(block)) {
            signalError("output block not usable");
            return;
        }
    }
}

bool C2VcuDec::giveBlock(const std::shared_ptr<C2GraphicBlock>& block) {
    const C2Handle* handle = block->handle();
    struct stat st;
    if (!handle || handle->numFds < 1 || fstat(handle->data[0], &st) != 0) {
        ALOGW("output block without a dma-buf");
        return false;
    }
    AL_TBuffer* frame = nullptr;
    AL_TBuffer* oldest = nullptr;
    {
        std::lock_guard<std::mutex> l(mLock);
        auto it = mSlots.find(st.st_ino);
        if (it != mSlots.end()) frame = it->second.frame;
        if (!frame && mSlots.size() >= kMaxSlots) {
            auto o = mSlots.end();
            for (auto i = mSlots.begin(); i != mSlots.end(); ++i) {
                if (!i->second.block && (o == mSlots.end() || i->second.used < o->second.used)) o = i;
            }
            if (o != mSlots.end()) {
                oldest = o->second.frame;
                mSlots.erase(o);
            }
        }
    }
    if (oldest) AL_Buffer_Unref(oldest);
    const bool isNew = !frame;
    if (isNew) frame = importBlock(block, handle->data[0]);
    if (!frame) return false;
    {
        std::lock_guard<std::mutex> l(mLock);
        Slot& slot = mSlots[st.st_ino];
        slot.frame = frame;
        slot.block = block;
        slot.used = ++mUseCount;
        ++mHeld;
    }
    if (!AL_Decoder_PutDisplayPicture(mDec, frame)) {
        ALOGE("AL_Decoder_PutDisplayPicture failed");
        (void)takeBlock(frame);
        return false;
    }
    return true;
}

// The block's dma-buf as a decoder frame buffer (one reference, ours); nullptr if the VCU cannot write it
AL_TBuffer* C2VcuDec::importBlock(const std::shared_ptr<C2GraphicBlock>& block, int blockFd) {
    ptrdiff_t uvOffset = 0;
    {
        const C2GraphicView view = block->map().get();
        if (view.error() || view.layout().type != C2PlanarLayout::TYPE_YUV) {
            ALOGW("output block: map error %d or not YUV", view.error());
            return nullptr;
        }
        const C2PlanarLayout& layout = view.layout();
        const C2PlaneInfo& y = layout.planes[C2PlanarLayout::PLANE_Y];
        const C2PlaneInfo& u = layout.planes[C2PlanarLayout::PLANE_U];
        const uint8_t* const* data = view.data();
        uvOffset = data[C2PlanarLayout::PLANE_U] - data[C2PlanarLayout::PLANE_Y];
        if (u.colInc != 2 || data[C2PlanarLayout::PLANE_V] != data[C2PlanarLayout::PLANE_U] + 1 ||
            y.rowInc != mPitch || u.rowInc != mPitch || uvOffset < (ptrdiff_t)mPitch * mAllocDim.iHeight) {
            ALOGW("output block layout: rows %d/%d (decoder %d), UV at %td, chroma step %d: not for the VCU", y.rowInc,
                  u.rowInc, mPitch, uvOffset, u.colInc);
            return nullptr;
        }
    }
    const off_t size = lseek(blockFd, 0, SEEK_END);
    if (size < uvOffset + (off_t)mPitch * mAllocDim.iHeight / 2) {
        ALOGW("output block: dma-buf of %lld bytes is too small", (long long)size);
        return nullptr;
    }
    const int fd = fcntl(blockFd, F_DUPFD_CLOEXEC, 0);  // stays open as long as the decoder has the buffer
    if (fd < 0) return nullptr;
    AL_HANDLE chunk = AL_LinuxDmaAllocator_ImportFromFd((AL_TLinuxDmaAllocator*)mAllocator, fd);
    AL_TBuffer* frame = chunk ? AL_PixMapBuffer_Create(mAllocator, &cbImportFreed, mAllocDim, mFourCC) : nullptr;
    const AL_TPlaneDescription planes[] = {
            {AL_PLANE_Y, 0, mPitch},
            {AL_PLANE_UV, (int32_t)uvOffset, mPitch},
    };
    if (!frame || !AL_PixMapBuffer_AddPlanes(frame, chunk, size, planes, 2)) {
        ALOGW("output block: cannot import its dma-buf into the decoder");
        if (frame) AL_Buffer_Destroy(frame);
        if (chunk) AL_Allocator_Free(mAllocator, chunk);
        close(fd);
        return nullptr;
    }
    AL_Buffer_AddMetaData(frame, (AL_TMetaData*)AL_PictureDecMetaData_Create());
    AL_Buffer_AddMetaData(frame, (AL_TMetaData*)AL_DisplayInfoMetaData_Create());
    AL_Buffer_SetUserData(frame, reinterpret_cast<void*>(static_cast<intptr_t>(fd)));
    AL_Buffer_Ref(frame);
    return frame;
}

// The block of a frame that leaves the decoder
std::shared_ptr<C2GraphicBlock> C2VcuDec::takeBlock(AL_TBuffer* frame) {
    std::lock_guard<std::mutex> l(mLock);
    for (auto& s : mSlots) {
        if (s.second.frame == frame && s.second.block) {
            --mHeld;
            mCond.notify_all();
            return std::move(s.second.block);
        }
    }
    return nullptr;
}

void C2VcuDec::onError(AL_ERR err) {
    if (AL_IS_ERROR_CODE(err)) {
        ALOGE("decoder error: %s", AL_Codec_ErrorToString(err));
        signalError("decoder error");
    } else {
        ALOGV("decoder warning: %s", AL_Codec_ErrorToString(err));
    }
}

// NV12 (decoder) -> the block's YUV 4:2:0 layout (NV12, NV21 or planar)
static void copyFrame(AL_TBuffer* frame, uint32_t left, uint32_t top, uint32_t w, uint32_t h, C2GraphicView& view) {
    const uint8_t* srcY = AL_PixMapBuffer_GetPlaneAddress(frame, AL_PLANE_Y);
    const uint8_t* srcUV = AL_PixMapBuffer_GetPlaneAddress(frame, AL_PLANE_UV);
    const size_t pitchY = AL_PixMapBuffer_GetPlanePitch(frame, AL_PLANE_Y);
    const size_t pitchUV = AL_PixMapBuffer_GetPlanePitch(frame, AL_PLANE_UV);
    srcY += top * pitchY + left;
    srcUV += (top / 2) * pitchUV + (left & ~1u);

    const C2PlanarLayout& layout = view.layout();
    uint8_t* const* data = view.data();
    const C2PlaneInfo& py = layout.planes[C2PlanarLayout::PLANE_Y];
    const C2PlaneInfo& pu = layout.planes[C2PlanarLayout::PLANE_U];
    const C2PlaneInfo& pv = layout.planes[C2PlanarLayout::PLANE_V];
    uint8_t* dstY = data[C2PlanarLayout::PLANE_Y];
    uint8_t* dstU = data[C2PlanarLayout::PLANE_U];
    uint8_t* dstV = data[C2PlanarLayout::PLANE_V];

    for (uint32_t y = 0; y < h; ++y) memcpy(dstY + y * py.rowInc, srcY + y * pitchY, w);

    const uint32_t cw = (w + 1) / 2;
    const uint32_t ch = (h + 1) / 2;
    if (pu.colInc == 2 && pv.colInc == 2 && dstV == dstU + 1 && pu.rowInc == pv.rowInc) {  // NV12
        for (uint32_t y = 0; y < ch; ++y) memcpy(dstU + y * pu.rowInc, srcUV + y * pitchUV, cw * 2);
        return;
    }
    for (uint32_t y = 0; y < ch; ++y) {  // NV21 / planar
        const uint8_t* s = srcUV + y * pitchUV;
        uint8_t* u = dstU + y * pu.rowInc;
        uint8_t* v = dstV + y * pv.rowInc;
        for (uint32_t x = 0; x < cw; ++x) {
            u[x * pu.colInc] = s[2 * x];
            v[x * pv.colInc] = s[2 * x + 1];
        }
    }
}

void C2VcuDec::deliverFrame(AL_TBuffer* frame, const AL_TInfoDecode& info, uint64_t index,
                            const std::unique_ptr<C2Work>* work) {
    const AL_TCropInfo& crop = info.tCrop;
    const uint32_t left = crop.bCropping ? crop.uCropOffsetLeft : 0;
    const uint32_t top = crop.bCropping ? crop.uCropOffsetTop : 0;
    const uint32_t right = crop.bCropping ? crop.uCropOffsetRight : 0;
    const uint32_t bottom = crop.bCropping ? crop.uCropOffsetBottom : 0;
    const uint32_t w = info.tDim.iWidth - left - right;
    const uint32_t h = info.tDim.iHeight - top - bottom;

    std::shared_ptr<C2BlockPool> pool;
    bool sizeChanged = false;
    bool delayChanged = false;
    uint32_t delay = 0;
    {
        std::lock_guard<std::mutex> l(mLock);
        pool = mPool;
        if (w != mWidth || h != mHeight) {
            mWidth = w;
            mHeight = h;
            sizeChanged = true;
        }
        delayChanged = mDelayChanged;
        mDelayChanged = false;
        delay = mOutputDelay;
    }
    std::shared_ptr<C2GraphicBlock> block;
    C2Rect rect(w, h);
    if (mZeroCopy) {
        block = takeBlock(frame);
        rect = C2Rect(w, h).at(left, top);
        if (!block) {
            ALOGE("frame %" PRIu64 " without its block", index);
            signalError("no output block");
            return;
        }
    } else {
        if (!pool) {
            ALOGE("no output pool for frame %" PRIu64, index);
            return;
        }
        const C2MemoryUsage usage = {C2MemoryUsage::CPU_READ, C2MemoryUsage::CPU_WRITE};
        c2_status_t err = C2_OK;
        // a surface pool says C2_BLOCKING / C2_TIMED_OUT while the client holds all its buffers: wait for one
        const auto deadline = std::chrono::steady_clock::now() + kFetchTimeout;
        for (;;) {
            err = pool->fetchGraphicBlock(w, h, HAL_PIXEL_FORMAT_YCBCR_420_888, usage, &block);
            if ((err != C2_BLOCKING && err != C2_TIMED_OUT) || std::chrono::steady_clock::now() > deadline) break;
            {
                std::lock_guard<std::mutex> l(mLock);
                if (mDropOutput) return;
            }
            usleep(2000);
        }
        if (err != C2_OK) {
            ALOGE("fetchGraphicBlock %ux%u failed: %d", w, h, err);
            signalError("no output block");
            return;
        }
        C2GraphicView view = block->map().get();
        if (view.error() || view.layout().type != C2PlanarLayout::TYPE_YUV) {
            ALOGE("output block map failed (%d) or not YUV", view.error());
            signalError("output block");
            return;
        }
        AL_Buffer_InvalidateMemory(frame);
        copyFrame(frame, left, top, w, h, view);
    }
    std::shared_ptr<C2Buffer> buffer = createGraphicBuffer(std::move(block), rect);
    {
        IntfImpl::Lock lock = mIntf->lock();
        buffer->setInfo(mIntf->getColorAspects_l());
    }

    std::vector<std::unique_ptr<C2Param>> updates;
    std::vector<std::unique_ptr<C2SettingResult>> failures;
    if (sizeChanged) {
        C2StreamPictureSizeInfo::output size(0u, w, h);
        if (mIntf->config({&size}, C2_MAY_BLOCK, &failures) == C2_OK) updates.push_back(C2Param::Copy(size));
    }
    if (delayChanged) {
        C2PortActualDelayTuning::output outputDelay(delay);
        if (mIntf->config({&outputDelay}, C2_MAY_BLOCK, &failures) == C2_OK) {
            updates.push_back(C2Param::Copy(outputDelay));
        }
    }

    auto fill = [&buffer, &updates](const std::unique_ptr<C2Work>& w) {
        w->worklets.front()->output.flags = (C2FrameData::flags_t)0;
        w->worklets.front()->output.buffers.clear();
        w->worklets.front()->output.buffers.push_back(buffer);
        w->worklets.front()->output.ordinal = w->input.ordinal;
        for (auto& p : updates) w->worklets.front()->output.configUpdate.push_back(std::move(p));
        w->workletsProcessed = 1u;
        w->result = C2_OK;
    };
    if (work) {
        fill(*work);
    } else {
        finish(index, fill);
    }
}

// ------------------------------------------------------------------------------------------------- store

namespace {

class CombinedReflector : public C2ParamReflector {
public:
    CombinedReflector(std::shared_ptr<C2ParamReflector> first, std::shared_ptr<C2ParamReflector> second)
        : mFirst(std::move(first)), mSecond(std::move(second)) {}
    std::unique_ptr<C2StructDescriptor> describe(C2Param::CoreIndex coreIndex) const override {
        if (mFirst) {
            std::unique_ptr<C2StructDescriptor> d = mFirst->describe(coreIndex);
            if (d) return d;
        }
        return mSecond ? mSecond->describe(coreIndex) : nullptr;
    }

private:
    const std::shared_ptr<C2ParamReflector> mFirst;
    const std::shared_ptr<C2ParamReflector> mSecond;
};

struct Declaration {
    const char* name;
    const char* mime;
    AL_ECodec codec;
};

const Declaration kDeclarations[] = {
        {kAvcName, MEDIA_MIMETYPE_VIDEO_AVC, AL_CODEC_AVC},
        {kHevcName, MEDIA_MIMETYPE_VIDEO_HEVC, AL_CODEC_HEVC},
};

class VcuDecStore : public C2ComponentStore {
public:
    explicit VcuDecStore(std::shared_ptr<C2ComponentStore> other)
        : mOther(std::move(other)),
          mHelper(std::make_shared<C2ReflectorHelper>()),
          mReflector(std::make_shared<CombinedReflector>(mHelper,
                                                         mOther ? mOther->getParamReflector() : nullptr)) {}

    C2String getName() const override { return mOther ? mOther->getName() : "android.componentStore.vcu"; }

    c2_status_t createComponent(C2String name, std::shared_ptr<C2Component>* const component) override {
        const Declaration* d = find(name);
        if (!d) return mOther ? mOther->createComponent(name, component) : C2_NOT_FOUND;
        if (access(kDevice, R_OK | W_OK) != 0) {
            ALOGE("%s: %s not accessible", d->name, kDevice);
            return C2_NO_INIT;
        }
        *component = std::make_shared<C2VcuDec>(d->name, mNextId++, d->codec, makeIntf(*d));
        return C2_OK;
    }

    c2_status_t createInterface(C2String name, std::shared_ptr<C2ComponentInterface>* const interface) override {
        const Declaration* d = find(name);
        if (!d) return mOther ? mOther->createInterface(name, interface) : C2_NOT_FOUND;
        *interface = std::make_shared<SimpleInterface<C2VcuDec::IntfImpl>>(d->name, mNextId++, makeIntf(*d));
        return C2_OK;
    }

    // The V4L2 store declares every V4L2 codec it knows (H.264/VP8/VP9/HEVC decoders, their secure variants, VP8/VP9
    // encoders); clients then create an interface for each listed name, probing /dev/video* each time: "No supported
    // profiles for H264 codec", "could not create interface for 'c2.v4l2.vp8.encoder'", 10 such names per codec list
    // (2026-12-15, two codec lists at boot). The ZynqMP has no V4L2 decoder (the VCU decoders are ours, above), so
    // pass on only the V4L2 encoders whose interface can be created, checked once.
    std::vector<std::shared_ptr<const C2Component::Traits>> listComponents() override {
        std::vector<std::shared_ptr<const C2Component::Traits>> list;
        if (mOther) {
            std::call_once(mOtherListOnce, [this] {
                for (const auto& t : mOther->listComponents()) {
                    if (!t || t->kind != C2Component::KIND_ENCODER) continue;
                    std::shared_ptr<C2ComponentInterface> intf;
                    if (mOther->createInterface(t->name, &intf) == C2_OK && intf) mOtherList.push_back(t);
                    else ALOGI("not listed: %s (no interface)", t->name.c_str());
                }
            });
            list = mOtherList;
        }
        for (const Declaration& d : kDeclarations) {
            auto traits = std::make_shared<C2Component::Traits>();
            traits->name = d.name;
            traits->domain = C2Component::DOMAIN_VIDEO;
            traits->kind = C2Component::KIND_DECODER;
            traits->rank = kRank;
            traits->mediaType = d.mime;
            list.push_back(traits);
        }
        return list;
    }

    c2_status_t copyBuffer(std::shared_ptr<C2GraphicBuffer> src, std::shared_ptr<C2GraphicBuffer> dst) override {
        return mOther ? mOther->copyBuffer(src, dst) : C2_OMITTED;
    }

    c2_status_t query_sm(const std::vector<C2Param*>& stackParams,
                         const std::vector<C2Param::Index>& heapParamIndices,
                         std::vector<std::unique_ptr<C2Param>>* const heapParams) const override {
        if (mOther) return mOther->query_sm(stackParams, heapParamIndices, heapParams);
        return stackParams.empty() && heapParamIndices.empty() ? C2_OK : C2_BAD_INDEX;
    }

    c2_status_t config_sm(const std::vector<C2Param*>& params,
                          std::vector<std::unique_ptr<C2SettingResult>>* const failures) override {
        if (mOther) return mOther->config_sm(params, failures);
        return params.empty() ? C2_OK : C2_BAD_INDEX;
    }

    std::shared_ptr<C2ParamReflector> getParamReflector() const override { return mReflector; }

    c2_status_t querySupportedParams_nb(std::vector<std::shared_ptr<C2ParamDescriptor>>* const params) const override {
        return mOther ? mOther->querySupportedParams_nb(params) : C2_OK;
    }

    c2_status_t querySupportedValues_sm(std::vector<C2FieldSupportedValuesQuery>& fields) const override {
        return mOther ? mOther->querySupportedValues_sm(fields) : C2_OK;
    }

private:
    static const Declaration* find(const C2String& name) {
        for (const Declaration& d : kDeclarations) {
            if (name == d.name) return &d;
        }
        return nullptr;
    }

    std::shared_ptr<C2VcuDec::IntfImpl> makeIntf(const Declaration& d) {
        return std::make_shared<C2VcuDec::IntfImpl>(mHelper, d.name, d.mime, d.codec);
    }

    const std::shared_ptr<C2ComponentStore> mOther;
    std::once_flag mOtherListOnce;
    std::vector<std::shared_ptr<const C2Component::Traits>> mOtherList;  // the V4L2 encoders that work
    const std::shared_ptr<C2ReflectorHelper> mHelper;
    const std::shared_ptr<C2ParamReflector> mReflector;
    std::atomic<c2_node_id_t> mNextId{0x1000};
};

}  // namespace

std::shared_ptr<C2ComponentStore> CreateVcuDecComponentStore(std::shared_ptr<C2ComponentStore> other) {
    return std::make_shared<VcuDecStore>(std::move(other));
}

}  // namespace android
