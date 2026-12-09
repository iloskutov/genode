/*
 * \brief  Lx_emul support for the power of acquired devices
 * \author Ivan Loskutov
 * \date   2026-12-09
 */

/*
 * This file is distributed under the terms of the GNU General Public License
 * version 2 or later.
 */

#ifndef _LX_EMUL__DEVICE_POWER_H_
#define _LX_EMUL__DEVICE_POWER_H_

#ifdef __cplusplus
extern "C" {
#endif

struct device_node;

/**
 * Switch the power domains of the platform device of 'node' off or on
 */
void lx_emul_device_power(const struct device_node *node, int on);

#ifdef __cplusplus
}
#endif

#endif /* _LX_EMUL__DEVICE_POWER_H_ */
