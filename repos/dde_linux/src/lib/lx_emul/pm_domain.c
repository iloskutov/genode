/*
 * \brief  Power domain of the devices of a driver, replaces genpd
 * \author Ivan Loskutov
 * \date   2026-12-09
 *
 * A device that is runtime suspended by its driver has its power domains
 * switched off by the platform driver, and on again before the driver
 * resumes it. A driver that uses it lists this file and
 * lx_emul/device_power.cc and enables CONFIG_PM.
 */

/*
 * This file is distributed under the terms of the GNU General Public License
 * version 2 or later.
 */

#include <linux/pm_domain.h>
#include <linux/pm_runtime.h>
#include <lx_emul/device_power.h>

static int lx_pm_domain_runtime_suspend(struct device *dev)
{
	int const err = pm_generic_runtime_suspend(dev);
	if (err)
		return err;

	lx_emul_device_power(dev->of_node, 0);
	return 0;
}


static int lx_pm_domain_runtime_resume(struct device *dev)
{
	lx_emul_device_power(dev->of_node, 1);
	return pm_generic_runtime_resume(dev);
}


static struct dev_pm_domain lx_pm_domain = {
	.ops = {
		.runtime_suspend = lx_pm_domain_runtime_suspend,
		.runtime_resume  = lx_pm_domain_runtime_resume,
	},
};


int dev_pm_domain_attach(struct device *dev, u32 flags)
{
	if (dev->of_node && !dev->pm_domain)
		dev->pm_domain = &lx_pm_domain;

	return 0;
}


void dev_pm_domain_detach(struct device *dev, bool power_off)
{
	if (dev->pm_domain == &lx_pm_domain)
		dev->pm_domain = NULL;
}
