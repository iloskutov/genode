/*
 * \brief  Lx_emul backend for the power of acquired devices
 * \author Ivan Loskutov
 * \date   2026-12-09
 */

/*
 * This file is distributed under the terms of the GNU General Public License
 * version 2 or later.
 */

#include <lx_kit/env.h>
#include <lx_emul/device_power.h>

extern "C" int of_device_is_compatible(const struct device_node *node,
                                       const char *compat);


void lx_emul_device_power(const struct device_node *node, int on)
{
	using namespace Lx_kit;

	env().devices.for_each([&] (Device &d) {
		if (of_device_is_compatible(node, d.compatible()))
			d.power(on); });
}
