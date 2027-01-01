/* SPDX-License-Identifier: GPL-2.0 */
/* rgba2nv12: is the converter in use? For the display compositor of a design where both read through one PS port. */
#ifndef _LINUX_RGBA2NV12_H
#define _LINUX_RGBA2NV12_H

#include <linux/kconfig.h>
#include <linux/types.h>

#if IS_REACHABLE(CONFIG_RGBA2NV12)
bool rgba2nv12_active(void);
#else
static inline bool rgba2nv12_active(void)
{
	return false;
}
#endif

#endif
