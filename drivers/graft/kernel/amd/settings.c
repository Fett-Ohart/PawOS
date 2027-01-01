// SPDX-License-Identifier: GPL-2.0-only
/*
 * Two settings that Linux only has as start options or for developers, for cards that crash under sudden load:
 *   paw_idle_sleep  "1" the 3D part of the chip may go to sleep between two pictures (GFXOFF), "0" it stays awake
 *   paw_pcie_gen    reads "NOW MOST HELD": the speed class of the slot now, the best one card and slot can do, and the one
 *                   it is held at (0: not held). Writing 1 to 5 holds it, 0 lets go
 * Both stay after the card had to be restarted: the driver asks for them again by itself.
 */
#include <linux/pci.h>
#include "amdgpu.h"
#include "amdgpu_gfx.h"
#include "amdgpu_smu.h"
#include "amd_pcie.h"

ssize_t graft_card_extra(struct drm_device *drm, const char *name, char *buf, const char *text);

static struct { struct amdgpu_device *adev; u32 speeds; int held; bool awake; } cards[4]; /* filled the first time somebody asks */
static DEFINE_MUTEX(lock);

static const u32 speeds[] = { CAIL_PCIE_LINK_SPEED_SUPPORT_GEN1, CAIL_PCIE_LINK_SPEED_SUPPORT_GEN2, CAIL_PCIE_LINK_SPEED_SUPPORT_GEN3,
	CAIL_PCIE_LINK_SPEED_SUPPORT_GEN4, CAIL_PCIE_LINK_SPEED_SUPPORT_GEN5 };

static int most(u32 mask) { int i; for (i = ARRAY_SIZE(speeds); i; i--) if (mask & speeds[i - 1]) break; return i; }
static int lanes(u32 mask)
{
	static const u32 wide[] = { CAIL_PCIE_LINK_WIDTH_SUPPORT_X1, CAIL_PCIE_LINK_WIDTH_SUPPORT_X2, CAIL_PCIE_LINK_WIDTH_SUPPORT_X4,
		CAIL_PCIE_LINK_WIDTH_SUPPORT_X8, CAIL_PCIE_LINK_WIDTH_SUPPORT_X12, CAIL_PCIE_LINK_WIDTH_SUPPORT_X16, CAIL_PCIE_LINK_WIDTH_SUPPORT_X32 };
	int i;
	for (i = ARRAY_SIZE(wide); i; i--) if (mask & wide[i - 1]) break;
	return i;
}

/* Bigger cards carry a switch of their own. The slot is what the bridge nearest to the processor talks to */
static int now(struct amdgpu_device *adev)
{
	struct pci_dev *d = adev->pdev;
	u16 v = 0;
	while (d->bus->self) d = d->bus->self;
	if (pcie_capability_read_word(d, PCI_EXP_LNKSTA, &v)) return 0;
	return v & PCI_EXP_LNKSTA_CLS;
}

static int hold(struct amdgpu_device *adev, int i, int gen)
{
	struct smu_context *smu = adev->powerplay.pp_handle;
	u32 mask = cards[i].speeds, before = adev->pm.pcie_gen_mask;
	int n, r;

	if (adev->flags & AMD_IS_APU || !is_support_sw_smu(adev) || !smu->ppt_funcs->update_pcie_parameters) return -EOPNOTSUPP;
	if (gen < 0 || gen > ARRAY_SIZE(speeds)) return -EINVAL;
	for (n = gen; gen && n < ARRAY_SIZE(speeds); n++) mask &= ~speeds[n];
	if (!most(mask)) return -EINVAL;
	adev->pm.pcie_gen_mask = mask; /* what the driver goes by when it sets the card up again */
	r = smu->ppt_funcs->update_pcie_parameters(smu, most(mask) - 1, lanes(adev->pm.pcie_mlw_mask));
	if (r) adev->pm.pcie_gen_mask = before;
	else cards[i].held = gen;
	return r;
}

ssize_t graft_card_extra(struct drm_device *drm, const char *name, char *buf, const char *text)
{
	struct amdgpu_device *adev = drm_to_adev(drm);
	bool sleep = !strcmp(name, "paw_idle_sleep");
	int i, value = 0, r;

	if (!sleep && strcmp(name, "paw_pcie_gen")) return -ENOENT;
	if (text && kstrtoint(text, 10, &value)) return -EINVAL;

	mutex_lock(&lock);
	for (i = 0; i < ARRAY_SIZE(cards) && cards[i].adev && cards[i].adev != adev; i++) ;
	if (i == ARRAY_SIZE(cards)) { r = -ENOENT; goto out; }
	if (!cards[i].adev) { cards[i].adev = adev; cards[i].speeds = adev->pm.pcie_gen_mask; }

	if (sleep) {
		if (!(adev->pm.pp_feature & PP_GFXOFF_MASK)) r = text ? -EOPNOTSUPP : -ENOENT;
		else if (!text) r = sysfs_emit(buf, "%d\n", !cards[i].awake);
		else {
			if (!value != cards[i].awake) amdgpu_gfx_off_ctrl(adev, !!value); /* it counts, so once each way */
			cards[i].awake = !value;
			r = 0;
		}
	}
	else if (!text) r = sysfs_emit(buf, "%d %d %d\n", now(adev), most(cards[i].speeds), cards[i].held);
	else r = hold(adev, i, value);
out:
	mutex_unlock(&lock);
	return r;
}
