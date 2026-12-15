/*
 * Copyright (C) 2026 The Android Open Source Project
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *      http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */

package vendor.amd.hardware.rpu;

import vendor.amd.hardware.rpu.RpuCoreInfo;

/**
 * The real-time processing unit of the AMD Zynq UltraScale+ MPSoC: two Cortex-R5F cores, run by Linux remoteproc
 * (xlnx_r5_remoteproc) in split mode. A core runs a firmware ELF from /vendor/firmware. A firmware that announces
 * an rpmsg endpoint named "rpmsg-raw" can be messaged with transact().
 *
 * Errors are service-specific errors with the ERROR_* codes below and a message.
 */
@VintfStability
interface IRpu {
    /** The core number is not in [0, getCoreCount()). */
    const int ERROR_INVALID_CORE = 1;
    /** Reading or writing the core's remoteproc sysfs attributes failed. */
    const int ERROR_SYSFS = 2;
    /** The core is not in a state that allows the request (start: not offline; transact: not running). */
    const int ERROR_BAD_STATE = 3;
    /** The firmware name is invalid or not in /vendor/firmware. */
    const int ERROR_NO_FIRMWARE = 4;
    /** The running firmware has no "rpmsg-raw" endpoint (yet). */
    const int ERROR_NO_ENDPOINT = 5;
    /** No reply within the timeout. */
    const int ERROR_TIMEOUT = 6;
    /** Sending or receiving the rpmsg message failed, or the message is too large. */
    const int ERROR_IO = 7;

    /** Largest request or reply of transact(): an rpmsg buffer (512 bytes) minus its header. */
    const int MAX_MESSAGE_SIZE = 496;

    /** Number of R5 cores (remoteproc instances), core numbers 0..count-1. */
    int getCoreCount();

    /** State, firmware and messaging availability of a core. */
    RpuCoreInfo getCoreInfo(int core);

    /**
     * Loads a firmware and starts the core. The core must be offline.
     *
     * @param firmware File name in /vendor/firmware; empty: the core's default (ro.vendor.rpu.core<N>.firmware).
     */
    void start(int core, String firmware);

    /** Stops the core (powers it down). No-op when it is offline. */
    void stop(int core);

    /**
     * Sends one rpmsg message to the core's "rpmsg-raw" endpoint and returns the next message it sends back.
     * Waits up to timeoutMs for the endpoint (after start()) and for the reply.
     */
    byte[] transact(int core, in byte[] request, int timeoutMs);
}
