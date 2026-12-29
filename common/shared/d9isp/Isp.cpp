/*
 * Copyright (C) 2026 Dmitriy Ivashin
 * SPDX-License-Identifier: CERN-OHL-S-2.0 OR LicenseRef-Commercial
 */
#define LOG_TAG "vendor.amd.hardware.d9isp"

#include "Isp.h"

#include <android-base/file.h>
#include <android-base/logging.h>
#include <android-base/properties.h>
#include <android-base/strings.h>
#include <android-base/unique_fd.h>
#include <dirent.h>
#include <fcntl.h>
#include <sys/ioctl.h>

#include <algorithm>
#include <cerrno>
#include <cstring>
#include <map>

#include <linux/videodev2.h>
#include "linux/d9isp.h"  // copy of the kernel's include/uapi/linux/d9isp.h (kernel/files)

namespace aidl::vendor::amd::hardware::d9isp {

namespace {

using android::base::unique_fd;

// tab order of the blocks (pipeline order)
const char* const kBlocks[] = {"DPC", "LSC", "BNR", "AWB", "AE", "AF", "Demosaic", "CCM", "Gamma", "Sharpening",
                               "Scaler", "Other"};

// the block of a control, from its id (include/uapi/linux/d9isp.h); *bypass: the block's bypass switch
std::string blockOf(uint32_t id, bool* bypass) {
    static const char* const kBypass[] = {"DPC", "LSC", "BNR", "AWB", "AE", "CCM", "Gamma", "Sharpening", "Scaler"};
    *bypass = false;
    if (id >= D9ISP_CID_DPC_BYPASS && id <= D9ISP_CID_SCALER_BYPASS) {
        *bypass = true;
        return kBypass[id - D9ISP_CID_DPC_BYPASS];
    }
    switch (id) {
        case D9ISP_CID_BAYER:
            return "Demosaic";
        case V4L2_CID_AUTO_WHITE_BALANCE:
        case V4L2_CID_RED_BALANCE:
        case V4L2_CID_BLUE_BALANCE:
            return "AWB";
        case V4L2_CID_EXPOSURE_AUTO:
            return "AE";
        case V4L2_CID_FOCUS_AUTO:
        case V4L2_CID_FOCUS_ABSOLUTE:
        case V4L2_CID_AUTO_FOCUS_START:
        case V4L2_CID_AUTO_FOCUS_STOP:
        case V4L2_CID_AUTO_FOCUS_STATUS:
            return "AF";
        case V4L2_CID_SATURATION:
            return "CCM";
        case V4L2_CID_SHARPNESS:
            return "Sharpening";
        case D9ISP_CID_GAMMA_RED:
        case D9ISP_CID_GAMMA_GREEN:
        case D9ISP_CID_GAMMA_BLUE:
            return "Gamma";
    }
    if (id >= D9ISP_CID_BASE) {
        uint32_t o = id - D9ISP_CID_BASE;
        if (o >= 0x10 && o < 0x20) return "DPC";
        if (o >= 0x20 && o < 0x28) return "LSC";
        if (o >= 0x28 && o < 0x30) return "BNR";
        if (o >= 0x30 && o < 0x40) return "AWB";
        if (o >= 0x40 && o < 0x60) return "AE";
        if (o >= 0x60 && o < 0x70) return "CCM";
        if (o >= 0x70 && o < 0x80) return "Sharpening";
        if (o >= 0x80 && o < 0x90) return "AF";
    }
    return "Other";
}

int blockRank(const std::string& b) {
    for (size_t i = 0; i < std::size(kBlocks); i++)
        if (b == kBlocks[i]) return static_cast<int>(i);
    return static_cast<int>(std::size(kBlocks));
}

ndk::ScopedAStatus errnoStatus(int e, const std::string& what) {
    return ndk::ScopedAStatus::fromServiceSpecificErrorWithMessage(e, (what + ": " + strerror(e)).c_str());
}

// CameraIdOffset of the external camera HAL's config (its default: 100)
int cameraIdOffset() {
    std::string xml;
    int offset = 100;
    if (android::base::ReadFileToString("/vendor/etc/external_camera_config.xml", &xml)) {
        size_t p = xml.find("<CameraIdOffset>");
        if (p != std::string::npos) offset = atoi(xml.c_str() + p + strlen("<CameraIdOffset>"));
    }
    return offset;
}

int xioctl(int fd, unsigned long req, void* arg) {
    int r;
    do {
        r = ioctl(fd, req, arg);
    } while (r < 0 && errno == EINTR);
    return r;
}

bool readValue(int fd, const v4l2_query_ext_ctrl& q, int64_t* value) {
    v4l2_ext_control c = {};
    v4l2_ext_controls cs = {};
    c.id = q.id;
    cs.which = V4L2_CTRL_WHICH_CUR_VAL;
    cs.count = 1;
    cs.controls = &c;
    if (xioctl(fd, VIDIOC_G_EXT_CTRLS, &cs) < 0) return false;
    *value = q.type == V4L2_CTRL_TYPE_INTEGER64 ? c.value64 : c.value;
    return true;
}

int writeValue(int fd, uint32_t id, uint32_t type, int64_t value) {
    v4l2_ext_control c = {};
    v4l2_ext_controls cs = {};
    c.id = id;
    if (type == V4L2_CTRL_TYPE_INTEGER64)
        c.value64 = value;
    else
        c.value = static_cast<int32_t>(value);
    cs.which = V4L2_CTRL_WHICH_CUR_VAL;
    cs.count = 1;
    cs.controls = &c;
    return xioctl(fd, VIDIOC_S_EXT_CTRLS, &cs) < 0 ? errno : 0;
}

}  // namespace

std::vector<IspPipeline> Isp::scan() {
    std::vector<std::pair<int, std::string>> nodes;
    if (DIR* d = opendir("/dev")) {
        while (dirent* e = readdir(d)) {
            int n;
            char tail;
            if (sscanf(e->d_name, "video%d%c", &n, &tail) == 1) nodes.emplace_back(n, std::string("/dev/") + e->d_name);
        }
        closedir(d);
    }
    std::sort(nodes.begin(), nodes.end());

    const int offset = cameraIdOffset();
    std::vector<IspPipeline> out;
    for (const auto& [num, path] : nodes) {
        unique_fd fd(open(path.c_str(), O_RDWR | O_CLOEXEC | O_NONBLOCK));
        if (fd < 0) continue;
        v4l2_capability cap = {};
        if (xioctl(fd, VIDIOC_QUERYCAP, &cap) < 0 || strcmp(reinterpret_cast<char*>(cap.driver), "d9isp") != 0)
            continue;
        IspPipeline p;
        p.index = static_cast<int32_t>(out.size());
        p.videoNode = path;
        p.cameraId = std::to_string(offset + num);
        p.name = reinterpret_cast<char*>(cap.card);
        d9isp_info info = {};
        if (xioctl(fd, D9ISP_IOC_G_INFO, &info) == 0) {
            info.sensor[sizeof(info.sensor) - 1] = 0;
            p.sensor = info.sensor;
            p.present = static_cast<int32_t>(info.present);
        }
        out.push_back(p);
    }
    return out;
}

ndk::ScopedAStatus Isp::getPipelines(std::vector<IspPipeline>* _aidl_return) {
    std::lock_guard<std::mutex> l(mLock);
    mPipelines = scan();
    *_aidl_return = mPipelines;
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus Isp::openPipeline(int32_t pipeline, int* fd) {
    if (mPipelines.empty()) mPipelines = scan();
    if (pipeline < 0 || pipeline >= static_cast<int32_t>(mPipelines.size()))
        return ndk::ScopedAStatus::fromExceptionCodeWithMessage(EX_ILLEGAL_ARGUMENT, "no such pipeline");
    *fd = open(mPipelines[pipeline].videoNode.c_str(), O_RDWR | O_CLOEXEC | O_NONBLOCK);
    if (*fd < 0) return errnoStatus(errno, "open " + mPipelines[pipeline].videoNode);
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus Isp::getControls(int32_t pipeline, std::vector<IspControl>* _aidl_return) {
    std::lock_guard<std::mutex> l(mLock);
    int raw;
    auto st = openPipeline(pipeline, &raw);
    if (!st.isOk()) return st;
    unique_fd fd(raw);

    std::vector<IspControl> ctrls;
    v4l2_query_ext_ctrl q = {};
    q.id = V4L2_CTRL_FLAG_NEXT_CTRL;
    while (xioctl(fd, VIDIOC_QUERY_EXT_CTRL, &q) == 0) {
        const uint32_t id = q.id;
        q.id |= V4L2_CTRL_FLAG_NEXT_CTRL;
        if (q.type == V4L2_CTRL_TYPE_CTRL_CLASS || (q.flags & V4L2_CTRL_FLAG_DISABLED)) continue;
        if (q.type != V4L2_CTRL_TYPE_INTEGER && q.type != V4L2_CTRL_TYPE_BOOLEAN && q.type != V4L2_CTRL_TYPE_MENU &&
            q.type != V4L2_CTRL_TYPE_BUTTON && q.type != V4L2_CTRL_TYPE_INTEGER64 &&
            q.type != V4L2_CTRL_TYPE_INTEGER_MENU)
            continue;  // compound / string controls: not for a slider
        IspControl c;
        c.id = static_cast<int32_t>(id);
        q.name[sizeof(q.name) - 1] = 0;
        c.name = q.name;
        c.type = static_cast<int32_t>(q.type);
        c.minimum = q.minimum;
        c.maximum = q.maximum;
        c.step = static_cast<int64_t>(q.step);
        c.defaultValue = q.default_value;
        c.flags = static_cast<int32_t>(q.flags);
        c.block = blockOf(id, &c.bypass);
        q.id = id;
        if (!(q.flags & V4L2_CTRL_FLAG_WRITE_ONLY) && q.type != V4L2_CTRL_TYPE_BUTTON &&
            !readValue(fd, q, &c.value))
            c.value = q.default_value;
        q.id = id | V4L2_CTRL_FLAG_NEXT_CTRL;
        if (q.type == V4L2_CTRL_TYPE_MENU || q.type == V4L2_CTRL_TYPE_INTEGER_MENU) {
            for (int64_t i = q.minimum; i <= q.maximum && i - q.minimum < 64; i++) {
                v4l2_querymenu m = {};
                m.id = id;
                m.index = static_cast<uint32_t>(i);
                if (xioctl(fd, VIDIOC_QUERYMENU, &m) < 0)
                    c.menu.push_back("");
                else if (q.type == V4L2_CTRL_TYPE_MENU)
                    c.menu.push_back(reinterpret_cast<char*>(m.name));
                else
                    c.menu.push_back(std::to_string(m.value));
            }
        }
        ctrls.push_back(std::move(c));
    }
    // block by block (pipeline order), the bypass switch first, otherwise the driver's order
    std::stable_sort(ctrls.begin(), ctrls.end(), [](const IspControl& a, const IspControl& b) {
        int ra = blockRank(a.block), rb = blockRank(b.block);
        if (ra != rb) return ra < rb;
        return a.bypass && !b.bypass;
    });
    *_aidl_return = std::move(ctrls);
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus Isp::setControl(int32_t pipeline, int32_t id, int64_t value, int64_t* _aidl_return) {
    std::lock_guard<std::mutex> l(mLock);
    int raw;
    auto st = openPipeline(pipeline, &raw);
    if (!st.isOk()) return st;
    unique_fd fd(raw);

    v4l2_query_ext_ctrl q = {};
    q.id = static_cast<uint32_t>(id);
    if (xioctl(fd, VIDIOC_QUERY_EXT_CTRL, &q) < 0) return errnoStatus(errno, "query control");
    int e = writeValue(fd, q.id, q.type, value);
    if (e) return errnoStatus(e, std::string("set ") + q.name);
    if (q.type == V4L2_CTRL_TYPE_BUTTON || !readValue(fd, q, _aidl_return)) *_aidl_return = value;
    LOG(DEBUG) << mPipelines[pipeline].videoNode << ": " << q.name << " = " << *_aidl_return;
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus Isp::setControls(int32_t pipeline, const std::vector<int32_t>& ids,
                                    const std::vector<int64_t>& values) {
    if (ids.size() != values.size() || ids.empty() || ids.size() > 64)
        return ndk::ScopedAStatus::fromExceptionCodeWithMessage(EX_ILLEGAL_ARGUMENT, "ids / values");
    std::lock_guard<std::mutex> l(mLock);
    int raw;
    auto st = openPipeline(pipeline, &raw);
    if (!st.isOk()) return st;
    unique_fd fd(raw);
    std::vector<v4l2_ext_control> c(ids.size());
    for (size_t i = 0; i < ids.size(); i++) {
        v4l2_query_ext_ctrl q = {};
        q.id = static_cast<uint32_t>(ids[i]);
        if (xioctl(fd, VIDIOC_QUERY_EXT_CTRL, &q) < 0) return errnoStatus(errno, "query control");
        c[i].id = q.id;
        if (q.type == V4L2_CTRL_TYPE_INTEGER64)
            c[i].value64 = values[i];
        else
            c[i].value = static_cast<int32_t>(values[i]);
    }
    v4l2_ext_controls cs = {};
    cs.which = V4L2_CTRL_WHICH_CUR_VAL;
    cs.count = static_cast<uint32_t>(c.size());
    cs.controls = c.data();
    if (xioctl(fd, VIDIOC_S_EXT_CTRLS, &cs) < 0) return errnoStatus(errno, "set controls");
    return ndk::ScopedAStatus::ok();
}

namespace {

std::string fmtQ(uint32_t v, int frac) {  // unsigned fixed point with 'frac' fraction bits, 2 decimals
    char b[32];
    snprintf(b, sizeof(b), "%.2f", static_cast<double>(v) / static_cast<double>(1u << frac));
    return b;
}

std::string fmtSize(uint32_t v) {  // [15:0] width, [31:16] height
    return std::to_string(v & 0xffff) + "x" + std::to_string(v >> 16);
}

std::string fmtHex(uint32_t v) {
    char b[16];
    snprintf(b, sizeof(b), "0x%03x", v);
    return b;
}

}  // namespace

ndk::ScopedAStatus Isp::getStatus(int32_t pipeline, std::vector<IspStatusEntry>* _aidl_return) {
    std::lock_guard<std::mutex> l(mLock);
    int raw;
    auto st = openPipeline(pipeline, &raw);
    if (!st.isOk()) return st;
    unique_fd fd(raw);
    d9isp_status s = {};
    if (xioctl(fd, D9ISP_IOC_G_STATUS, &s) < 0) return errnoStatus(errno, "status");

    std::vector<IspStatusEntry> out;
    auto add = [&out](const char* key, const char* group, const char* label, int64_t r, std::string text) {
        IspStatusEntry e;
        e.key = key;
        e.group = group;
        e.label = label;
        e.raw = r;
        e.text = std::move(text);
        out.push_back(std::move(e));
    };
    auto num = [&add](const char* key, const char* group, const char* label, uint32_t v) {
        add(key, group, label, v, std::to_string(v));
    };
    num("streaming", "Pipeline", "Streaming", s.streaming);
    num("frames", "Pipeline", "Frames written", s.frames);
    num("frames.dropped", "Pipeline", "Frames dropped (no buffer)", s.frames_dropped);
    num("scaler.dropped", "Pipeline", "Frames dropped at the scaler", s.scaler_dropped);
    add("bypass.req", "Pipeline", "Bypass requested", s.bypass_req, fmtHex(s.bypass_req));
    add("bypass.active", "Pipeline", "Bypass in effect", s.bypass_active, fmtHex(s.bypass_active));

    num("csi.frames", "CSI-2", "Frames received", s.csi2_frames);
    num("csi.errors", "CSI-2", "Errors", s.csi2_errors);
    num("csi.dropped", "CSI-2", "Lines dropped", s.csi2_lines_dropped);
    add("csi.isr", "CSI-2", "Interrupts seen", s.csi2_isr_seen, fmtHex(s.csi2_isr_seen));
    add("csi.vc0", "CSI-2", "Last frame (lines x bytes)", s.csi2_vc0_info,
        std::to_string(s.csi2_vc0_info >> 16) + " x " + std::to_string(s.csi2_vc0_info & 0xffff));

    add("dpc.size", "DPC", "Size", s.dpc_size, fmtSize(s.dpc_size));
    num("dpc.hot", "DPC", "Hot pixels corrected", s.dpc_hot);
    num("dpc.cold", "DPC", "Cold pixels corrected", s.dpc_cold);
    num("dpc.frames", "DPC", "Frames", s.dpc_frames);
    num("dpc.late", "DPC", "Late", s.dpc_late);
    add("lsc.size", "LSC", "Size", s.lsc_size, fmtSize(s.lsc_size));
    num("lsc.frames", "LSC", "Frames", s.lsc_frames);
    add("bnr.size", "BNR", "Size", s.bnr_size, fmtSize(s.bnr_size));
    num("bnr.changed", "BNR", "Pixels changed", s.bnr_changed);
    num("bnr.frames", "BNR", "Frames", s.bnr_frames);
    num("bnr.late", "BNR", "Late", s.bnr_late);

    static const char* const kRgb[] = {"r", "g", "b"};
    static const char* const kRgbL[] = {"R", "G", "B"};
    for (int i = 0; i < 3; i++) {
        std::string k = std::string("awb.gain.") + kRgb[i];
        std::string lab = std::string("Gain ") + kRgbL[i];
        add(k.c_str(), "AWB", lab.c_str(), s.awb_gain[i], fmtQ(s.awb_gain[i], 10));
    }
    for (int i = 0; i < 3; i++) {
        std::string k = std::string("awb.mean.") + kRgb[i];
        std::string lab = std::string("Mean ") + kRgbL[i];
        add(k.c_str(), "AWB", lab.c_str(), s.awb_mean[i], fmtQ(s.awb_mean[i], 8));
    }
    num("awb.frames", "AWB", "Frames", s.awb_frames);

    add("ae.mean", "AE", "Mean (raw codes)", s.ae_mean, std::to_string(s.ae_mean >> 4));
    num("ae.lines", "AE", "Sensor lines", s.ae_lines);
    add("ae.again", "AE", "Analog gain", s.ae_again, fmtQ(s.ae_again, 10));
    add("ae.dgain", "AE", "Digital gain", s.ae_dgain, fmtQ(s.ae_dgain, 10));
    num("ae.converged", "AE", "Converged", s.ae_converged);
    num("ae.sat", "AE", "Saturated pixels", s.ae_sat_count);
    num("ae.requests", "AE", "Sensor requests", s.ae_requests);
    num("ae.lapsed", "AE", "Requests lapsed", s.ae_lapsed);
    num("ae.errors", "AE", "Sensor write errors", s.ae_errors);
    add("ae.lines.range", "AE", "Lines range", s.ae_lines_max,
        std::to_string(s.ae_lines_min) + " .. " + std::to_string(s.ae_lines_max));
    add("ae.again.range", "AE", "Analog gain range", s.ae_again_max,
        fmtQ(s.ae_again_min, 10) + " .. " + fmtQ(s.ae_again_max, 10));

    d9isp_info info = {};
    if (xioctl(fd, D9ISP_IOC_G_INFO, &info) == 0 && (info.present & (1u << D9ISP_BLK_AF))) {
        add("af.state", "AF", "State", s.af_status,
            s.af_status & V4L2_AUTO_FOCUS_STATUS_BUSY      ? "focusing"
            : s.af_status & V4L2_AUTO_FOCUS_STATUS_REACHED ? "in focus"
            : s.af_status & V4L2_AUTO_FOCUS_STATUS_FAILED  ? "no contrast"
                                                           : "idle");
        num("af.position", "AF", "Lens position", static_cast<uint32_t>(s.af_position));
        num("af.contrast", "AF", "Contrast", s.af_contrast);
        num("af.scans", "AF", "Scans", s.af_scans);
        v4l2_control c = {.id = V4L2_CID_FOCUS_AUTO, .value = 0};
        if (xioctl(fd, VIDIOC_G_CTRL, &c) == 0) num("af.auto", "AF", "Auto focus", static_cast<uint32_t>(c.value));
    }
    for (int i = 0; i < 9; i++) {
        std::string k = "ccm.m" + std::to_string(i / 3) + std::to_string(i % 3);
        std::string lab = "M" + std::to_string(i / 3) + std::to_string(i % 3);
        char b[32];
        snprintf(b, sizeof(b), "%.3f", s.ccm_matrix[i] / 1024.0);
        add(k.c_str(), "CCM", lab.c_str(), s.ccm_matrix[i], b);
    }
    num("ccm.frames", "CCM", "Frames", s.ccm_frames);
    add("sharp.size", "Sharpening", "Size", s.sharp_size, fmtSize(s.sharp_size));
    num("sharp.changed", "Sharpening", "Pixels changed", s.sharp_changed);
    num("sharp.frames", "Sharpening", "Frames", s.sharp_frames);
    *_aidl_return = std::move(out);
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus Isp::clearErrors(int32_t pipeline) {
    std::lock_guard<std::mutex> l(mLock);
    int raw;
    auto st = openPipeline(pipeline, &raw);
    if (!st.isOk()) return st;
    unique_fd fd(raw);
    if (xioctl(fd, D9ISP_IOC_CLR_ERRORS, nullptr) < 0) return errnoStatus(errno, "clear errors");
    return ndk::ScopedAStatus::ok();
}

// raw registers: the driver wants CAP_SYS_ADMIN (the service's, init .rc); only on debuggable builds
ndk::ScopedAStatus Isp::readRegister(int32_t pipeline, int32_t offset, int32_t* _aidl_return) {
    if (!android::base::GetBoolProperty("ro.debuggable", false)) return errnoStatus(EPERM, "registers");
    std::lock_guard<std::mutex> l(mLock);
    int raw;
    auto st = openPipeline(pipeline, &raw);
    if (!st.isOk()) return st;
    unique_fd fd(raw);
    d9isp_reg r = {};
    r.offset = static_cast<uint32_t>(offset);
    if (xioctl(fd, D9ISP_IOC_REG_READ, &r) < 0) return errnoStatus(errno, "register read");
    *_aidl_return = static_cast<int32_t>(r.value);
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus Isp::writeRegister(int32_t pipeline, int32_t offset, int32_t value) {
    if (!android::base::GetBoolProperty("ro.debuggable", false)) return errnoStatus(EPERM, "registers");
    std::lock_guard<std::mutex> l(mLock);
    int raw;
    auto st = openPipeline(pipeline, &raw);
    if (!st.isOk()) return st;
    unique_fd fd(raw);
    d9isp_reg r = {};
    r.offset = static_cast<uint32_t>(offset);
    r.value = static_cast<uint32_t>(value);
    if (xioctl(fd, D9ISP_IOC_REG_WRITE, &r) < 0) return errnoStatus(errno, "register write");
    LOG(INFO) << mPipelines[pipeline].videoNode << ": register " << std::hex << offset << " = " << value;
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus Isp::resetControls(int32_t pipeline) {
    std::vector<IspControl> ctrls;
    auto st = getControls(pipeline, &ctrls);
    if (!st.isOk()) return st;
    std::lock_guard<std::mutex> l(mLock);
    int raw;
    st = openPipeline(pipeline, &raw);
    if (!st.isOk()) return st;
    unique_fd fd(raw);
    for (const auto& c : ctrls) {
        if ((c.flags & (V4L2_CTRL_FLAG_READ_ONLY | V4L2_CTRL_FLAG_GRABBED)) || c.type == V4L2_CTRL_TYPE_BUTTON ||
            c.value == c.defaultValue)
            continue;
        if (int e = writeValue(fd, static_cast<uint32_t>(c.id), static_cast<uint32_t>(c.type), c.defaultValue))
            LOG(WARNING) << "reset " << c.name << ": " << strerror(e);
    }
    return ndk::ScopedAStatus::ok();
}

}  // namespace aidl::vendor::amd::hardware::d9isp
