/*
 * \brief  State of the host shim of Genode's base library
 * \date   2026-12-15
 */

/*
 * This file is part of the Genode OS framework, which is distributed
 * under the terms of the GNU Affero General Public License version 3.
 */

#ifndef _SHIM_H_
#define _SHIM_H_

namespace Shim {

	extern bool          verbose;
	extern unsigned long warnings;

	/**
	 * Deliver the queued local submits in their order
	 */
	unsigned dispatch_signals();
}

#endif /* _SHIM_H_ */
